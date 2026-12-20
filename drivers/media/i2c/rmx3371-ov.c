// SPDX-License-Identifier: GPL-2.0-only
/*
 * RMX3371 raw camera bring-up. Only QTech OV64B and Shine OV02B10
 * modules with the validated local 24 MHz mode tables are supported.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <media/v4l2-cci.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>

#include "rmx3371-ov-profiles.h"

#define RMX_XCLK 24000000

struct rmx_profile {
	const char *name;
	unsigned int addr, width, height, lanes;
	s64 link_freq;
	u32 pixel_rate;
	const char *supplies[4];
	u8 delay_ms[4];
	u8 nrails, clk_delay, reset_delay;
	bool main;
};

static const struct rmx_profile qtech = {
	.name = "ov64b", .addr = 0x36, .width = 4624, .height = 3468,
	.lanes = 4, .link_freq = 849600000, .pixel_rate = 679680000,
	.supplies = { "avdd", "afvdd", "dvdd", "dovdd" },
	.delay_ms = { 2, 0, 2, 2 }, .nrails = 4,
	.clk_delay = 3, .reset_delay = 4, .main = true,
};

static const struct rmx_profile shine = {
	.name = "ov02b10", .addr = 0x3d, .width = 1600, .height = 1200,
	.lanes = 1, .link_freq = 330000000, .pixel_rate = 66000000,
	.supplies = { "dovdd", "avdd" }, .delay_ms = { 1, 1 },
	.nrails = 2, .clk_delay = 1, .reset_delay = 9,
};

struct rmx_sensor {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct v4l2_ctrl_handler ctrls;
	struct regulator *rails[4];
	struct gpio_desc *reset;
	struct clk *clk;
	struct regmap *map, *eeprom;
	const struct rmx_profile *profile;
	bool programmed;
};

static inline struct rmx_sensor *sensor_of(struct v4l2_subdev *sd)
{
	return container_of(sd, struct rmx_sensor, sd);
}

static void rmx_disable_rails(struct rmx_sensor *s, int n)
{
	while (n > 0)
		regulator_disable(s->rails[--n]);
}

static int rmx_power_on(struct device *dev)
{
	struct rmx_sensor *s = sensor_of(dev_get_drvdata(dev));
	const struct rmx_profile *p = s->profile;
	int i, ret;

	gpiod_set_value_cansleep(s->reset, 1);
	for (i = 0; i < p->nrails; i++) {
		ret = regulator_enable(s->rails[i]);
		if (ret)
			goto unwind;
		if (p->delay_ms[i])
			fsleep(1000 * p->delay_ms[i]);
	}
	ret = clk_prepare_enable(s->clk);
	if (ret)
		goto unwind;
	if (clk_get_rate(s->clk) != RMX_XCLK) {
		clk_disable_unprepare(s->clk);
		ret = -EINVAL;
		goto unwind;
	}
	fsleep(1000 * p->clk_delay);
	gpiod_set_value_cansleep(s->reset, 0);
	fsleep(1000 * p->reset_delay);
	return 0;
unwind:
	rmx_disable_rails(s, i);
	return ret;
}

static int rmx_power_off(struct device *dev)
{
	struct rmx_sensor *s = sensor_of(dev_get_drvdata(dev));

	gpiod_set_value_cansleep(s->reset, 1);
	fsleep(1000);
	clk_disable_unprepare(s->clk);
	rmx_disable_rails(s, s->profile->nrails);
	return 0;
}

/*
 * The SM8250 CCI controller resets after a timeout. The first ID transfer
 * after power-up may time out even for a present part. Only retry these
 * read-only identity checks. Never replay a stream command or table write.
 */
static int rmx_id_read(struct regmap *map, u32 reg, u64 *value)
{
	int attempt, ret;

	for (attempt = 0; attempt < 3; attempt++) {
		ret = cci_read(map, reg, value, NULL);
		if (ret != -ETIMEDOUT)
			return ret;
		if (attempt < 2)
			fsleep(20000);
	}

	return -ETIMEDOUT;
}

/* The downstream 0x5a64 is a module selector derived from EEPROM[10].
 * Read only this byte. Never program the EEPROM or actuator PID.
 */
static int rmx_identify(struct rmx_sensor *s)
{
	u64 id = 0, variant = 0;
	int ret;

	if (!s->profile->main) {
		ret = rmx_id_read(s->map, CCI_REG16(0x02), &id);
		if (ret)
			return ret;
		return id == 0x002b ? 0 : -ENODEV;
	}
	ret = rmx_id_read(s->map, CCI_REG16(0x300a), &id);
	if (ret || id != 0x5664)
		return ret ?: -ENODEV;
	ret = rmx_id_read(s->eeprom, CCI_REG8(0x000a), &variant);
	if (ret)
		return ret;
	return variant == 0xea ? 0 : -ENODEV;
}

static int rmx_gate(struct rmx_sensor *s, bool on)
{
	int err = 0;

	if (s->profile->main)
		return cci_write(s->map, CCI_REG8(0x0100), on, NULL);

	cci_write(s->map, CCI_REG8(0xfd), 3, &err);
	return cci_write(s->map, CCI_REG8(0xc2), on, &err);
}

static int rmx_control(struct v4l2_ctrl *ctrl)
{
	struct rmx_sensor *s = container_of(ctrl->handler, struct rmx_sensor, ctrls);
	int err = 0;

	/* Controls and stream changes share the subdev state lock. */
	if (!s->programmed)
		return 0;
	if (s->profile->main) {
		switch (ctrl->id) {
		case V4L2_CID_EXPOSURE:
			return cci_write(s->map, CCI_REG16(0x3501), ctrl->val, NULL);
		case V4L2_CID_ANALOGUE_GAIN:
			return cci_write(s->map, CCI_REG16(0x3508), ctrl->val, NULL);
		default:
			return -EINVAL;
		}
	}

	cci_write(s->map, CCI_REG8(0xfd), 1, &err);
	switch (ctrl->id) {
	case V4L2_CID_EXPOSURE:
		cci_write(s->map, CCI_REG8(0x0e), ctrl->val >> 8, &err);
		cci_write(s->map, CCI_REG8(0x0f), ctrl->val & 0xff, &err);
		break;
	case V4L2_CID_ANALOGUE_GAIN:
		cci_write(s->map, CCI_REG8(0x22), ctrl->val, &err);
		break;
	default:
		return -EINVAL;
	}
	return cci_write(s->map, CCI_REG8(0xfe), 2, &err);
}

static int rmx_enable(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
		      u32 pad, u64 streams)
{
	struct rmx_sensor *s = sensor_of(sd);
	int ret;

	ret = pm_runtime_resume_and_get(sd->dev);
	if (ret < 0)
		return ret;
	ret = rmx_identify(s);
	if (ret)
		goto power_down;
	if (s->profile->main) {
		/* Isolate software reset from the remaining writes. */
		ret = cci_multi_reg_write(s->map, ov64_init, 1, NULL);
		if (ret)
			goto power_down;
		fsleep(5000);
		ret = cci_multi_reg_write(s->map, ov64_init + 1,
					  ARRAY_SIZE(ov64_init) - 1, NULL);
		if (!ret)
			ret = cci_multi_reg_write(s->map, ov64_mode,
						  ARRAY_SIZE(ov64_mode), NULL);
	} else {
		ret = cci_multi_reg_write(s->map, ov02_mode,
					  ARRAY_SIZE(ov02_mode), NULL);
	}
	if (ret)
		goto power_down;
	s->programmed = true;
	ret = __v4l2_ctrl_handler_setup(&s->ctrls);
	if (!ret)
		ret = rmx_gate(s, true);
	if (!ret)
		return 0;
	s->programmed = false;
power_down:
	pm_runtime_put_sync_suspend(sd->dev);
	return ret;
}

static int rmx_disable(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
		       u32 pad, u64 streams)
{
	struct rmx_sensor *s = sensor_of(sd);
	int ret = rmx_gate(s, false);

	s->programmed = false;
	if (ret)
		dev_warn(sd->dev, "standby failed (%d), asserting reset\n", ret);
	pm_runtime_put_sync_suspend(sd->dev);
	return 0;
}

static int rmx_enum_code(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index || code->pad)
		return -EINVAL;
	code->code = MEDIA_BUS_FMT_SBGGR10_1X10;
	return 0;
}

static int rmx_enum_size(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
			 struct v4l2_subdev_frame_size_enum *size)
{
	const struct rmx_profile *p = sensor_of(sd)->profile;

	if (size->index || size->pad || size->code != MEDIA_BUS_FMT_SBGGR10_1X10)
		return -EINVAL;
	size->min_width = size->max_width = p->width;
	size->min_height = size->max_height = p->height;
	return 0;
}

static int rmx_format(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
		      struct v4l2_subdev_format *fmt)
{
	const struct rmx_profile *p = sensor_of(sd)->profile;

	if (fmt->pad || fmt->stream)
		return -EINVAL;
	fmt->format = (struct v4l2_mbus_framefmt) {
		.width = p->width,
		.height = p->height,
		.code = MEDIA_BUS_FMT_SBGGR10_1X10,
		.field = V4L2_FIELD_NONE,
		.colorspace = V4L2_COLORSPACE_RAW,
		.quantization = V4L2_QUANTIZATION_FULL_RANGE,
		.xfer_func = V4L2_XFER_FUNC_NONE,
	};
	*v4l2_subdev_state_get_format(state, 0) = fmt->format;
	return 0;
}

static int rmx_init_state(struct v4l2_subdev *sd, struct v4l2_subdev_state *state)
{
	struct v4l2_subdev_format fmt = {};

	return rmx_format(sd, state, &fmt);
}

static const struct v4l2_subdev_pad_ops pad_ops = {
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = rmx_format,
	.enum_mbus_code = rmx_enum_code,
	.enum_frame_size = rmx_enum_size,
	.enable_streams = rmx_enable,
	.disable_streams = rmx_disable,
};

static const struct v4l2_subdev_video_ops video_ops = {
	.s_stream = v4l2_subdev_s_stream_helper,
};

static const struct v4l2_subdev_ops subdev_ops = {
	.video = &video_ops,
	.pad = &pad_ops,
};

static const struct v4l2_subdev_internal_ops internal_ops = {
	.init_state = rmx_init_state,
};

static const struct media_entity_operations entity_ops = {
	.link_validate = v4l2_subdev_link_validate,
};

static const struct v4l2_ctrl_ops control_ops = {
	.s_ctrl = rmx_control,
};

static int rmx_parse_bus(struct device *dev, const struct rmx_profile *p)
{
	struct v4l2_fwnode_endpoint bus = { .bus_type = V4L2_MBUS_CSI2_DPHY };
	struct fwnode_handle *ep;
	int ret;

	ep = fwnode_graph_get_next_endpoint(dev_fwnode(dev), NULL);
	if (!ep)
		return -EINVAL;
	ret = v4l2_fwnode_endpoint_alloc_parse(ep, &bus);
	fwnode_handle_put(ep);
	if (ret)
		return ret;
	if (bus.bus.mipi_csi2.num_data_lanes != p->lanes ||
	    bus.nr_of_link_frequencies != 1 ||
	    bus.link_frequencies[0] != p->link_freq)
		ret = -EINVAL;
	v4l2_fwnode_endpoint_free(&bus);
	return ret;
}

static int rmx_controls(struct rmx_sensor *s)
{
	struct v4l2_ctrl_handler *h = &s->ctrls;
	const struct rmx_profile *p = s->profile;
	struct v4l2_fwnode_device_properties props;
	struct v4l2_ctrl *c;
	int ret;

	ret = v4l2_fwnode_device_parse(s->sd.dev, &props);
	if (ret)
		return ret;
	ret = v4l2_ctrl_handler_init(h, 6);
	if (ret)
		return ret;
	c = v4l2_ctrl_new_int_menu(h, NULL, V4L2_CID_LINK_FREQ, 0, 0, &p->link_freq);
	if (c)
		c->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	c = v4l2_ctrl_new_std(h, NULL, V4L2_CID_PIXEL_RATE,
			      p->pixel_rate, p->pixel_rate, 1, p->pixel_rate);
	if (c)
		c->flags |= V4L2_CTRL_FLAG_READ_ONLY;
	v4l2_ctrl_new_std(h, &control_ops, V4L2_CID_EXPOSURE, 4,
			  p->main ? 4064 : 1200, 1, p->main ? 0xfe0 : 0x21a);
	v4l2_ctrl_new_std(h, &control_ops, V4L2_CID_ANALOGUE_GAIN,
			  p->main ? 256 : 16, p->main ? 3840 : 240,
			  1, p->main ? 2048 : 16);
	ret = v4l2_ctrl_new_fwnode_properties(h, NULL, &props);
	if (ret || h->error) {
		ret = ret ?: h->error;
		v4l2_ctrl_handler_free(h);
		return ret;
	}
	s->sd.ctrl_handler = h;
	s->sd.state_lock = h->lock;
	return 0;
}

static int rmx_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	const struct rmx_profile *p = device_get_match_data(dev);
	struct i2c_client *eeprom;
	struct rmx_sensor *s;
	int i, ret;

	if (!p || client->addr != p->addr)
		return -ENODEV;
	ret = rmx_parse_bus(dev, p);
	if (ret)
		return dev_err_probe(dev, ret, "invalid CSI-2 link\n");
	s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;
	s->profile = p;
	v4l2_i2c_subdev_init(&s->sd, client, &subdev_ops);
	v4l2_i2c_subdev_set_name(&s->sd, client, p->name, NULL);
	s->map = devm_cci_regmap_init_i2c(client, p->main ? 16 : 8);
	if (IS_ERR(s->map))
		return PTR_ERR(s->map);
	if (p->main) {
		eeprom = devm_i2c_new_dummy_device(dev, client->adapter, 0x50);
		if (IS_ERR(eeprom))
			return PTR_ERR(eeprom);
		s->eeprom = devm_cci_regmap_init_i2c(eeprom, 16);
		if (IS_ERR(s->eeprom))
			return PTR_ERR(s->eeprom);
	}

	s->clk = devm_clk_get(dev, NULL);
	if (IS_ERR(s->clk))
		return dev_err_probe(dev, PTR_ERR(s->clk), "master clock\n");
	if (clk_get_rate(s->clk) != RMX_XCLK)
		return dev_err_probe(dev, -EINVAL, "requires 24 MHz MCLK\n");
	s->reset = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(s->reset))
		return dev_err_probe(dev, PTR_ERR(s->reset), "reset GPIO\n");
	for (i = 0; i < p->nrails; i++) {
		s->rails[i] = devm_regulator_get_optional(dev, p->supplies[i]);
		if (IS_ERR(s->rails[i]))
			return dev_err_probe(dev, PTR_ERR(s->rails[i]),
					     "missing %s\n", p->supplies[i]);
	}
	ret = rmx_power_on(dev);
	if (ret)
		return dev_err_probe(dev, ret, "power on\n");
	ret = rmx_identify(s);
	rmx_power_off(dev);
	if (ret)
		return dev_err_probe(dev, ret, "unverified %s module\n", p->name);

	ret = rmx_controls(s);
	if (ret)
		return ret;
	s->sd.internal_ops = &internal_ops;
	s->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	s->sd.entity.ops = &entity_ops;
	s->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	s->pad.flags = MEDIA_PAD_FL_SOURCE;
	ret = media_entity_pads_init(&s->sd.entity, 1, &s->pad);
	if (ret)
		goto free_ctrl;
	ret = v4l2_subdev_init_finalize(&s->sd);
	if (ret)
		goto free_entity;
	pm_runtime_set_suspended(dev);
	pm_runtime_enable(dev);
	ret = v4l2_async_register_subdev_sensor(&s->sd);
	if (!ret) {
		dev_info(dev, "%s detected, %ux%u RAW10\n", p->name,
			 p->width, p->height);
		return 0;
	}
	pm_runtime_disable(dev);
	v4l2_subdev_cleanup(&s->sd);
free_entity:
	media_entity_cleanup(&s->sd.entity);
free_ctrl:
	v4l2_ctrl_handler_free(&s->ctrls);
	return ret;
}

static void rmx_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct device *dev = &client->dev;

	v4l2_async_unregister_subdev(sd);
	pm_runtime_disable(dev);
	if (!pm_runtime_status_suspended(dev))
		rmx_power_off(dev);
	pm_runtime_set_suspended(dev);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(sd->ctrl_handler);
}

static const struct dev_pm_ops rmx_pm = {
	SET_RUNTIME_PM_OPS(rmx_power_off, rmx_power_on, NULL)
};

static const struct of_device_id rmx_ids[] = {
	{ .compatible = "qtech,rmx3371-ov64b", .data = &qtech },
	{ .compatible = "shine,rmx3371-ov02b10", .data = &shine },
	{}
};
MODULE_DEVICE_TABLE(of, rmx_ids);

static struct i2c_driver rmx_driver = {
	.driver = {
		.name = "rmx3371-ov",
		.of_match_table = rmx_ids,
		.pm = &rmx_pm,
	},
	.probe = rmx_probe,
	.remove = rmx_remove,
};
module_i2c_driver(rmx_driver);

MODULE_DESCRIPTION("Realme RMX3371 rear OmniVision sensor bring-up");
MODULE_LICENSE("GPL");
