// SPDX-License-Identifier: GPL-2.0-only
/*
 * Power-on sequence of an external Qualcomm modem (SDX55M) behind PCIe,
 * exposed as the regulator that powers the PCIe endpoint.
 *
 * The modem has its own PMIC on the SPMI bus of the application processor.
 * A software-triggered warm reset of that PMIC's PON peripheral restarts the
 * modem into its primary boot loader. Without it the modem keeps whatever
 * state it had before the application processor rebooted, and its boot
 * loader can take a path that ends in a crash dump instead of mission mode.
 *
 * The PCIe host enables its endpoint supply before it releases PERST# and
 * trains the link, so restarting the modem from the enable callback gives
 * the order the modem needs: reset, then link training.
 *
 * Before the application processor reboots or powers off, the modem is shut
 * down cleanly through its subsystem control (SSCTL) QMI service and, once
 * the PCIe link is down, restarted into its boot loader, in the order of the
 * downstream esoc driver. A modem
 * that is cut off in mission mode instead keeps its memory and asks for a
 * crash dump on the next boot.
 */

#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/reboot.h>
#include <linux/soc/qcom/qmi.h>
#include <linux/workqueue.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/of_regulator.h>

#define PON_PERPH_TYPE		0x04
#define PON_PERPH_SUBTYPE	0x05
#define PON_SW_RST_S2_CTL	0x62
#define PON_SW_RST_S2_CTL2	0x63
#define PON_SW_RST_GO		0x64

#define PON_TYPE		0x01
#define PON_RESET_TYPE_WARM	0x01
#define PON_RESET_EN		BIT(7)
#define PON_SW_RST_GO_VAL	0xa5

#define SSCTL_DEFAULT_INSTANCE		0x10	/* stock: qcom,ssctl-instance-id */
#define SSCTL_SHUTDOWN_REQ		0x21
#define SSCTL_SHUTDOWN_READY_IND	0x21
#define SSCTL_MAX_MSG_LEN		7

struct ssctl_shutdown_resp {
	struct qmi_response_type_v01 resp;
};

static const struct qmi_elem_info ssctl_shutdown_resp_ei[] = {
	{
		.data_type	= QMI_STRUCT,
		.elem_len	= 1,
		.elem_size	= sizeof(struct qmi_response_type_v01),
		.array_type	= NO_ARRAY,
		.tlv_type	= 0x02,
		.offset		= offsetof(struct ssctl_shutdown_resp, resp),
		.ei_array	= qmi_response_type_v01_ei,
	},
	{}
};

static const struct qmi_elem_info ssctl_shutdown_ind_ei[] = {
	{}
};

struct ext_mdm_pon {
	struct device *dev;
	struct regmap *regmap;
	u32 base;
	struct gpio_desc *ap2mdm_status;
	struct gpio_desc *mdm2ap_status;
	bool enabled;
	unsigned int resets;

	/* Clean shutdown before reboot/power-off */
	u32 ssctl_instance;
	struct qmi_handle qmi;
	bool qmi_ready;
	struct delayed_work qmi_work;
	struct mutex ssctl_lock;	/* ssctl, ssctl_up */
	struct sockaddr_qrtr ssctl;
	bool ssctl_up;
	struct completion shutdown_ind;
	struct notifier_block reboot_nb;
	bool clean_shutdown;
};

static int ext_mdm_pon_warm_reset(struct ext_mdm_pon *pon)
{
	unsigned int type, subtype;
	int ret;

	ret = regmap_read(pon->regmap, pon->base + PON_PERPH_TYPE, &type);
	if (!ret)
		ret = regmap_read(pon->regmap, pon->base + PON_PERPH_SUBTYPE,
				  &subtype);
	if (ret) {
		dev_err(pon->dev, "cannot read the modem PMIC PON: %d\n", ret);
		return ret;
	}
	if (type != PON_TYPE || subtype < 1 || subtype > 5) {
		dev_err(pon->dev, "0x%x is not a PON peripheral (type 0x%x subtype 0x%x)\n",
			pon->base, type, subtype);
		return -ENODEV;
	}

	ret = regmap_write(pon->regmap, pon->base + PON_SW_RST_S2_CTL2, 0);
	if (ret)
		return ret;
	/* At least 10 sleep clock cycles */
	usleep_range(500, 1000);
	ret = regmap_write(pon->regmap, pon->base + PON_SW_RST_S2_CTL,
			   PON_RESET_TYPE_WARM);
	if (ret)
		return ret;
	ret = regmap_write(pon->regmap, pon->base + PON_SW_RST_S2_CTL2,
			   PON_RESET_EN);
	if (ret)
		return ret;
	usleep_range(500, 1000);
	return regmap_write(pon->regmap, pon->base + PON_SW_RST_GO,
			    PON_SW_RST_GO_VAL);
}

static int ext_mdm_pon_mdm2ap(struct ext_mdm_pon *pon)
{
	return pon->mdm2ap_status ? gpiod_get_value_cansleep(pon->mdm2ap_status) : -1;
}

static int ext_mdm_pon_enable(struct regulator_dev *rdev)
{
	struct ext_mdm_pon *pon = rdev_get_drvdata(rdev);
	int before = ext_mdm_pon_mdm2ap(pon);
	int ret;

	gpiod_set_value_cansleep(pon->ap2mdm_status, 0);

	ret = ext_mdm_pon_warm_reset(pon);
	if (ret) {
		/* Leave the modem as it is rather than keep PCIe from coming up */
		dev_err(pon->dev, "modem warm reset failed (%d), using it as found\n", ret);
	} else {
		pon->resets++;
	}

	/* PON sequence of the modem PMIC */
	msleep(150);
	gpiod_set_value_cansleep(pon->ap2mdm_status, 1);

	dev_info(pon->dev, "modem %s (reset #%u), mdm2ap-status %d -> %d\n",
		 ret ? "NOT reset" : "warm reset", pon->resets, before,
		 ext_mdm_pon_mdm2ap(pon));

	pon->enabled = true;
	return 0;
}

static int ext_mdm_pon_disable(struct regulator_dev *rdev)
{
	struct ext_mdm_pon *pon = rdev_get_drvdata(rdev);

	/*
	 * The modem PMIC has no rail the application processor may switch.
	 * The next enable restarts the modem anyway.
	 */
	dev_info(pon->dev, "endpoint supply released, mdm2ap-status %d\n",
		 ext_mdm_pon_mdm2ap(pon));
	pon->enabled = false;
	return 0;
}

static int ext_mdm_pon_is_enabled(struct regulator_dev *rdev)
{
	struct ext_mdm_pon *pon = rdev_get_drvdata(rdev);

	return pon->enabled;
}

static int ext_mdm_pon_new_server(struct qmi_handle *qmi, struct qmi_service *svc)
{
	struct ext_mdm_pon *pon = container_of(qmi, struct ext_mdm_pon, qmi);

	if (svc->version != 2 || svc->instance != pon->ssctl_instance)
		return -EINVAL;

	mutex_lock(&pon->ssctl_lock);
	pon->ssctl.sq_family = AF_QIPCRTR;
	pon->ssctl.sq_node = svc->node;
	pon->ssctl.sq_port = svc->port;
	pon->ssctl_up = true;
	mutex_unlock(&pon->ssctl_lock);

	dev_info(pon->dev, "modem subsystem control up (node %u port %u)\n",
		 svc->node, svc->port);
	return 0;
}

static void ext_mdm_pon_del_server(struct qmi_handle *qmi, struct qmi_service *svc)
{
	struct ext_mdm_pon *pon = container_of(qmi, struct ext_mdm_pon, qmi);

	mutex_lock(&pon->ssctl_lock);
	pon->ssctl_up = false;
	mutex_unlock(&pon->ssctl_lock);

	dev_info(pon->dev, "modem subsystem control gone\n");
}

static const struct qmi_ops ext_mdm_pon_qmi_ops = {
	.new_server = ext_mdm_pon_new_server,
	.del_server = ext_mdm_pon_del_server,
};

static void ext_mdm_pon_shutdown_ind(struct qmi_handle *qmi, struct sockaddr_qrtr *sq,
				     struct qmi_txn *txn, const void *data)
{
	struct ext_mdm_pon *pon = container_of(qmi, struct ext_mdm_pon, qmi);

	complete(&pon->shutdown_ind);
}

static const struct qmi_msg_handler ext_mdm_pon_qmi_handlers[] = {
	{
		.type = QMI_INDICATION,
		.msg_id = SSCTL_SHUTDOWN_READY_IND,
		.ei = ssctl_shutdown_ind_ei,
		.decoded_size = 0,
		.fn = ext_mdm_pon_shutdown_ind,
	},
	{}
};

/* QRTR may register after this driver has probed: retry until it is there */
static void ext_mdm_pon_qmi_work(struct work_struct *work)
{
	struct ext_mdm_pon *pon = container_of(to_delayed_work(work),
					       struct ext_mdm_pon, qmi_work);
	static unsigned int tries;
	int ret;

	ret = qmi_handle_init(&pon->qmi, SSCTL_MAX_MSG_LEN, &ext_mdm_pon_qmi_ops,
			      ext_mdm_pon_qmi_handlers);
	if (ret) {
		if (++tries < 60) {
			schedule_delayed_work(&pon->qmi_work, 2 * HZ);
			return;
		}
		dev_err(pon->dev, "no QMI handle (%d): no clean modem shutdown\n", ret);
		return;
	}

	ret = qmi_add_lookup(&pon->qmi, QMI_SERVICE_ID_SSCTL, 2, pon->ssctl_instance);
	if (ret) {
		dev_err(pon->dev, "SSCTL lookup failed (%d)\n", ret);
		qmi_handle_release(&pon->qmi);
		return;
	}

	pon->qmi_ready = true;
	dev_info(pon->dev, "watching for modem subsystem control (SSCTL instance %u)\n",
		 pon->ssctl_instance);
}

static bool ext_mdm_pon_ssctl_shutdown(struct ext_mdm_pon *pon)
{
	struct ssctl_shutdown_resp resp = {};
	struct sockaddr_qrtr sq;
	struct qmi_txn txn;
	bool up;
	int ret;

	mutex_lock(&pon->ssctl_lock);
	up = pon->qmi_ready && pon->ssctl_up;
	sq = pon->ssctl;
	mutex_unlock(&pon->ssctl_lock);

	if (!up) {
		dev_info(pon->dev, "modem not in mission mode, no shutdown request\n");
		return false;
	}

	reinit_completion(&pon->shutdown_ind);
	ret = qmi_txn_init(&pon->qmi, &txn, ssctl_shutdown_resp_ei, &resp);
	if (ret < 0)
		return false;

	ret = qmi_send_request(&pon->qmi, &sq, &txn, SSCTL_SHUTDOWN_REQ, 0, NULL, NULL);
	if (ret < 0) {
		dev_err(pon->dev, "cannot send modem shutdown request (%d)\n", ret);
		qmi_txn_cancel(&txn);
		return false;
	}

	ret = qmi_txn_wait(&txn, 5 * HZ);
	if (ret < 0) {
		dev_err(pon->dev, "no answer to the modem shutdown request (%d)\n", ret);
		return false;
	}
	if (resp.resp.result) {
		dev_err(pon->dev, "modem refused to shut down (error %u)\n", resp.resp.error);
		return false;
	}

	/* stock subsystem_restart waits 10 s for the shutdown-ready indication */
	if (wait_for_completion_timeout(&pon->shutdown_ind, 10 * HZ))
		dev_info(pon->dev, "modem shut down cleanly\n");
	else
		dev_info(pon->dev, "modem accepted shutdown, no ready indication in 10 s\n");
	return true;
}

/*
 * Reboot/power-off, step 1 (reboot notifiers run before device_shutdown(), while
 * MHI and QRTR still work): ask the modem to shut down.
 */
static int ext_mdm_pon_reboot(struct notifier_block *nb, unsigned long action, void *data)
{
	struct ext_mdm_pon *pon = container_of(nb, struct ext_mdm_pon, reboot_nb);

	if (!pon->enabled)
		return NOTIFY_DONE;

	pon->clean_shutdown = ext_mdm_pon_ssctl_shutdown(pon);
	return NOTIFY_DONE;
}

/*
 * Step 2, from device_shutdown(): the PCIe controller consumes this regulator,
 * so the MHI controller below it has already been shut down. As esoc does
 * after the link is powered off: ap2mdm-status low, then restart the modem
 * into its boot loader so that it does not come back up on its own.
 */
static void ext_mdm_pon_shutdown(struct platform_device *pdev)
{
	struct ext_mdm_pon *pon = platform_get_drvdata(pdev);
	int ret;

	if (!pon || !pon->enabled)
		return;

	/*
	 * After a clean shutdown, as esoc ESOC_FORCE_PWR_OFF: status low, then
	 * reset. Otherwise, as esoc ESOC_PRIMARY_REBOOT: reset first, so that a
	 * modem still in mission mode does not see the status fall (a crash of
	 * the application processor to it); status goes low only afterwards.
	 */
	if (pon->clean_shutdown) {
		gpiod_set_value_cansleep(pon->ap2mdm_status, 0);
		ret = ext_mdm_pon_warm_reset(pon);
	} else {
		ret = ext_mdm_pon_warm_reset(pon);
		gpiod_set_value_cansleep(pon->ap2mdm_status, 0);
	}
	dev_info(pon->dev, "modem %s, link down, warm reset %d\n",
		 pon->clean_shutdown ? "shut down cleanly" : "NOT shut down cleanly", ret);
}

static const struct regulator_ops ext_mdm_pon_ops = {
	.enable = ext_mdm_pon_enable,
	.disable = ext_mdm_pon_disable,
	.is_enabled = ext_mdm_pon_is_enabled,
};

static int ext_mdm_pon_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct regulator_config config = {};
	struct regulator_desc *desc;
	struct regulator_dev *rdev;
	struct ext_mdm_pon *pon;
	int ret;

	pon = devm_kzalloc(dev, sizeof(*pon), GFP_KERNEL);
	desc = devm_kzalloc(dev, sizeof(*desc), GFP_KERNEL);
	if (!pon || !desc)
		return -ENOMEM;
	pon->dev = dev;

	pon->regmap = dev_get_regmap(dev->parent, NULL);
	if (!pon->regmap)
		return dev_err_probe(dev, -ENODEV, "no regmap of the modem PMIC\n");

	ret = device_property_read_u32(dev, "reg", &pon->base);
	if (ret)
		return dev_err_probe(dev, ret, "no reg\n");

	pon->ap2mdm_status = devm_gpiod_get(dev, "ap2mdm-status", GPIOD_OUT_LOW);
	if (IS_ERR(pon->ap2mdm_status))
		return dev_err_probe(dev, PTR_ERR(pon->ap2mdm_status),
				     "no ap2mdm-status gpio\n");

	pon->mdm2ap_status = devm_gpiod_get_optional(dev, "mdm2ap-status", GPIOD_IN);
	if (IS_ERR(pon->mdm2ap_status))
		return dev_err_probe(dev, PTR_ERR(pon->mdm2ap_status),
				     "bad mdm2ap-status gpio\n");

	desc->name = dev_name(dev);
	desc->type = REGULATOR_VOLTAGE;
	desc->owner = THIS_MODULE;
	desc->ops = &ext_mdm_pon_ops;

	config.dev = dev;
	config.of_node = dev->of_node;
	config.driver_data = pon;
	config.init_data = of_get_regulator_init_data(dev, dev->of_node, desc);

	rdev = devm_regulator_register(dev, desc, &config);
	if (IS_ERR(rdev))
		return dev_err_probe(dev, PTR_ERR(rdev), "cannot register regulator\n");

	platform_set_drvdata(pdev, pon);
	pon->ssctl_instance = SSCTL_DEFAULT_INSTANCE;
	device_property_read_u32(dev, "qcom,ssctl-instance-id", &pon->ssctl_instance);
	mutex_init(&pon->ssctl_lock);
	init_completion(&pon->shutdown_ind);
	INIT_DELAYED_WORK(&pon->qmi_work, ext_mdm_pon_qmi_work);
	schedule_delayed_work(&pon->qmi_work, 0);

	pon->reboot_nb.notifier_call = ext_mdm_pon_reboot;
	ret = devm_register_reboot_notifier(dev, &pon->reboot_nb);
	if (ret)
		dev_warn(dev, "no reboot notifier (%d): no clean modem shutdown\n", ret);

	dev_info(dev, "external modem PON at 0x%x, mdm2ap-status %d\n",
		 pon->base, ext_mdm_pon_mdm2ap(pon));
	return 0;
}

static const struct of_device_id ext_mdm_pon_of_match[] = {
	{ .compatible = "qcom,ext-mdm-pon" },
	{ }
};
MODULE_DEVICE_TABLE(of, ext_mdm_pon_of_match);

static struct platform_driver ext_mdm_pon_driver = {
	.probe = ext_mdm_pon_probe,
	.shutdown = ext_mdm_pon_shutdown,
	.driver = {
		.name = "qcom-ext-mdm-pon",
		.of_match_table = ext_mdm_pon_of_match,
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(ext_mdm_pon_driver);

MODULE_DESCRIPTION("Power-on sequence of an external Qualcomm PCIe modem");
MODULE_LICENSE("GPL");
