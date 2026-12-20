// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2024, Teguh Sobirin <teguh@sobir.in>.
 *
 * This driver is for the switch-mode battery charger power delivery
 * and boost hardware found in pm8150b and related PMICs.
 * This work based on pmi8998 charger driver by 
 * Caleb Connolly <caleb.connolly@linaro.org>
 * Should be merged with the existing charger driver in the future.
 */

#include <linux/bits.h>
#include <linux/devm-helpers.h>
#include <linux/iio/consumer.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeirq.h>
#include <linux/of.h>
#include <linux/power_supply.h>
#include <linux/regmap.h>
#include <linux/types.h>
#include <linux/workqueue.h>

/* clang-format off */
#define BATTERY_CHARGER_STATUS_1			0x06
#define ICL_INCR_REQ_FOR_PRECHG_BIT			BIT(7)
#define ZERO_CHARGE_CURRENT_BIT				BIT(6)
#define STEP_CHARGING_STATUS_SHIFT			3
#define STEP_CHARGING_STATUS_MASK			GENMASK(5, 3)
#define BATTERY_CHARGER_STATUS_MASK			GENMASK(2, 0)

#define BATTERY_CHARGER_STATUS_2			0x07
#define DROP_IN_BATTERY_VOLTAGE_REFERENCE_BIT		BIT(7)
#define VBATT_LTET_RECHARGE_BIT				BIT(6)
#define VBATT_GTET_INHIBIT_BIT				BIT(5)
#define VBATT_GTET_FLOAT_VOLTAGE_BIT			BIT(4)
#define BATT_GT_FULL_ON_BIT				BIT(3)
#define CHARGER_ERROR_STATUS_SFT_EXPIRE_BIT		BIT(2)
#define CHARGER_ERROR_STATUS_BAT_OV_BIT			BIT(1)
#define CHARGER_ERROR_STATUS_BAT_TERM_MISSING_BIT	BIT(0)

#define BATTERY_CHARGER_STATUS_4		0x0A
#define CHARGE_CURRENT_REFERENCE_MASK		GENMASK(7, 0)

#define BATTERY_CHARGER_STATUS_7_REG		0x0D
#define BAT_TEMP_STATUS_SOFT_LIMIT_MASK		GENMASK(5, 4)
#define BAT_TEMP_STATUS_HOT_SOFT_BIT		BIT(5)
#define BAT_TEMP_STATUS_COLD_SOFT_BIT		BIT(4)
#define BAT_TEMP_STATUS_HARD_LIMIT_MASK		GENMASK(3, 2)
#define BAT_TEMP_STATUS_TOO_HOT_BIT		BIT(3)
#define BAT_TEMP_STATUS_TOO_COLD_BIT		BIT(2)
#define BAT_TEMP_STATUS_TOO_HOT_AFP_BIT		BIT(1)
#define BAT_TEMP_STATUS_TOO_COLD_AFP_BIT	BIT(0)

#define CHARGING_ENABLE_CMD			0x42
#define CHARGING_ENABLE_CMD_BIT			BIT(0)
#define CHARGING_ENABLE_POF_BIT			BIT(1)

#define CHGR_CFG2				0x51
#define EN_FAVOR_IN_BIT				BIT(5)
#define BAT_OV_ECC_BIT				BIT(4)
#define I_TERM_BIT				BIT(3)
#define AUTO_RECHG_BIT				BIT(2)
#define SOC_BASED_RECHG_BIT			BIT(1)
#define CHARGER_INHIBIT_BIT			BIT(0)

#define PRE_CHARGE_CURRENT_CFG			0x60
#define PRE_CHARGE_CURRENT_SETTING_MASK		GENMASK(2, 0)

#define FAST_CHARGE_CURRENT_CFG			0x61
#define FAST_CHARGE_CURRENT_SETTING_MASK	GENMASK(7, 0)

#define TCCC_CHARGE_CURRENT_TERMINATION_CFG	0x63
#define TCCC_CHARGE_CURRENT_TERMINATION_MASK	GENMASK(3, 0)

#define FLOAT_VOLTAGE_CFG			0x70
#define FLOAT_VOLTAGE_SETTING_MASK		GENMASK(7, 0)
#define FLOAT_VOLTAGE_MIN_UV			3600000
#define FLOAT_VOLTAGE_MAX_UV			4790000
#define FLOAT_VOLTAGE_STEP_UV			10000
#define FLOAT_VOLTAGE_CEILING_UV		4350000

#define CHGR_ENG_CHARGING_CFG			0xc0
#define CHGR_ITERM_USE_ANALOG_BIT		BIT(3)

#define CHARGE_RCHG_SOC_THRESHOLD_CFG_REG	0x7D
#define CHARGE_RCHG_SOC_THRESHOLD_CFG_MASK	GENMASK(7, 0)

#define ICL_STATUS				0x107
#define ICL_INPUT_CURRENT_LIMIT_MASK		GENMASK(7, 0)

#define AICL_STATUS				0x108
#define AICL_INPUT_CURRENT_LIMIT_MASK		GENMASK(7, 0)

#define POWER_PATH_STATUS				0x10B
#define P_PATH_INPUT_SS_DONE_BIT			BIT(7)
#define P_PATH_USBIN_SUSPEND_STS_BIT			BIT(6)
#define P_PATH_DCIN_SUSPEND_STS_BIT			BIT(5)
#define P_PATH_USE_USBIN_BIT				BIT(4)
#define P_PATH_USE_DCIN_BIT				BIT(3)
#define P_PATH_POWER_PATH_MASK				GENMASK(2, 1)
#define P_PATH_VALID_INPUT_POWER_SOURCE_STS_BIT		BIT(0)

#define OTG_CFG					0x153
#define OTG_RESERVED_BIT			BIT(7)
#define FAST_ROLE_SWAP_START_OPTION_BIT		BIT(6)
#define DIS_OTG_ON_TSD_BIT			BIT(5)
#define OTG_CFG_4_BIT				BIT(4)
#define EN_SOC_BASED_OTG_UVLO_BIT		BIT(3)
#define ENABLE_OTG_IN_DEBUG_MODE_BIT		BIT(2)
#define OTG_EN_SRC_CFG_BIT			BIT(1)
#define OTG_HICCUP_CNTR_RST_TIMER_SEL_BIT	BIT(0)

#define APSD_STATUS				0x307
#define APSD_STATUS_7_BIT			BIT(7)
#define HVDCP_CHECK_TIMEOUT_BIT			BIT(6)
#define SLOW_PLUGIN_TIMEOUT_BIT			BIT(5)
#define ENUMERATION_DONE_BIT			BIT(4)
#define VADP_CHANGE_DONE_AFTER_AUTH_BIT		BIT(3)
#define QC_AUTH_DONE_STATUS_BIT			BIT(2)
#define QC_CHARGER_BIT				BIT(1)
#define APSD_DTC_STATUS_DONE_BIT		BIT(0)

#define APSD_RESULT_STATUS			0x308
#define APSD_RESULT_STATUS_7_BIT		BIT(7)
#define APSD_RESULT_STATUS_MASK			GENMASK(6, 0)
#define QC_3P0_BIT				BIT(6)
#define QC_2P0_BIT				BIT(5)
#define FLOAT_CHARGER_BIT			BIT(4)
#define DCP_CHARGER_BIT				BIT(3)
#define CDP_CHARGER_BIT				BIT(2)
#define OCP_CHARGER_BIT				BIT(1)
#define SDP_CHARGER_BIT				BIT(0)

#define USBIN_INT_RT_STS_OFFSET			0x310
#define USBIN_PLUGIN_RT_STS_BIT			BIT(4)

#define USBIN_CMD_IL				0x340
#define USBIN_SUSPEND_BIT			BIT(0)

#define CMD_APSD				0x341
#define APSD_RERUN_BIT				BIT(0)

#define CMD_ICL_OVERRIDE			0x342
#define ICL_OVERRIDE_BIT			BIT(0)

#define TYPE_C_CFG				0x358
#define BC1P2_START_ON_CC_BIT			BIT(7)

#define HVDCP_PULSE_COUNT_MAX			0x35b
#define HVDCP_PULSE_COUNT_MAX_QC2_MASK		GENMASK(7, 6)

#define USBIN_ADAPTER_ALLOW_CFG			0x360
#define USBIN_ADAPTER_ALLOW_MASK		GENMASK(3, 0)

#define USBIN_OPTIONS_1_CFG			0x362
#define HVDCP_AUTH_ALG_EN_CFG_BIT		BIT(6)
#define HVDCP_AUTONOMOUS_MODE_EN_CFG_BIT	BIT(5)
#define BC1P2_SRC_DETECT_BIT			BIT(3)
#define HVDCP_EN_BIT				BIT(2)
#define HVDCP_NO_AUTH_QC3_CFG_BIT		BIT(1)

#define USBIN_LOAD_CFG				0x365
#define ICL_OVERRIDE_AFTER_APSD_BIT		BIT(4)
#define USBIN_AICL_STEP_TIMING_SEL_MASK		GENMASK(3, 2)
#define USBIN_IN_COLLAPSE_GF_SEL_MASK		GENMASK(1, 0)

#define USBIN_ICL_OPTIONS			0x366
#define CFG_USB3P0_SEL_BIT			BIT(2)
#define USB51_MODE_BIT				BIT(1)
#define USBIN_MODE_CHG_BIT			BIT(0)

#define USBIN_CURRENT_LIMIT_CFG			0x370
#define USBIN_CURRENT_LIMIT_MASK		GENMASK(7, 0)

#define USBIN_AICL_OPTIONS_CFG			0x380
#define SUSPEND_ON_COLLAPSE_USBIN_BIT		BIT(7)
#define USBIN_AICL_PERIODIC_RERUN_EN_BIT	BIT(4)
#define USBIN_AICL_ADC_EN_BIT			BIT(3)
#define USBIN_AICL_EN_BIT			BIT(2)

#define USBIN_5V_AICL_THRESHOLD_CFG		0x381
#define USBIN_5V_AICL_THRESHOLD_CFG_MASK	GENMASK(2, 0)

#define USBIN_CONT_AICL_THRESHOLD_CFG		0x384
#define USBIN_CONT_AICL_THRESHOLD_CFG_MASK	GENMASK(5, 0)

#define DCIN_CMD_IL				0x440
#define DCIN_SUSPEND_BIT			BIT(0)

#define TYPE_C_SNK_STATUS			0x506
#define TYPE_C_MISC_STATUS			0x50b
#define TYPEC_SNK_SRC_MODE_BIT			BIT(6)
#define DETECTED_SRC_TYPE_MASK			GENMASK(6, 0)
#define SNK_RP_STD_DAM_BIT			BIT(6)
#define SNK_RP_1P5_DAM_BIT			BIT(5)
#define SNK_RP_3P0_DAM_BIT			BIT(4)
#define SNK_DAM_MASK				GENMASK(6, 4)
#define SNK_DAM_500MA_BIT			BIT(6)
#define SNK_DAM_1500MA_BIT			BIT(5)
#define SNK_DAM_3000MA_BIT			BIT(4)
#define SNK_RP_STD_BIT				BIT(3)
#define SNK_RP_1P5_BIT				BIT(2)
#define SNK_RP_3P0_BIT				BIT(1)
#define SNK_RP_SHORT_BIT			BIT(0)

#define TYPE_C_MODE_CFG				0x544
#define TYPEC_TRY_MODE_MASK			GENMASK(4, 3)
#define EN_TRY_SNK_BIT				BIT(4)
#define EN_TRY_SRC_BIT				BIT(3)
#define TYPEC_POWER_ROLE_CMD_MASK		GENMASK(2, 0)
#define EN_SRC_ONLY_BIT				BIT(2)
#define EN_SNK_ONLY_BIT				BIT(1)
#define TYPEC_DISABLE_CMD_BIT			BIT(0)

#define TYPEC_TYPE_C_VCONN_CONTROL		0x546
#define VCONN_EN_ORIENTATION_BIT		BIT(2)
#define VCONN_EN_VALUE_BIT			BIT(1)
#define VCONN_EN_SRC_BIT			BIT(0)

#define TYPE_C_DEBUG_ACCESS_SINK		0x54a
#define TYPEC_DEBUG_ACCESS_SINK_MASK		GENMASK(4, 0)

#define DEBUG_ACCESS_SRC_CFG			0x54C
#define EN_UNORIENTED_DEBUG_ACCESS_SRC_BIT	BIT(0)

#define TYPE_C_EXIT_STATE_CFG			0x550
#define BYPASS_VSAFE0V_DURING_ROLE_SWAP_BIT	BIT(3)
#define SEL_SRC_UPPER_REF_BIT			BIT(2)
#define EXIT_SNK_BASED_ON_CC_BIT		BIT(0)

#define TYPE_C_INTERRUPT_EN_CFG_1			0x55e
#define TYPEC_LEGACY_CABLE_INT_EN_BIT			BIT(7)
#define TYPEC_NONCOMPLIANT_LEGACY_CABLE_INT_EN_BIT	BIT(6)
#define TYPEC_TRYSOURCE_DETECT_INT_EN_BIT		BIT(5)
#define TYPEC_TRYSINK_DETECT_INT_EN_BIT			BIT(4)
#define TYPEC_CCOUT_DETACH_INT_EN_BIT			BIT(3)
#define TYPEC_CCOUT_ATTACH_INT_EN_BIT			BIT(2)
#define TYPEC_VBUS_DEASSERT_INT_EN_BIT			BIT(1)
#define TYPEC_VBUS_ASSERT_INT_EN_BIT			BIT(0)

#define BARK_BITE_WDOG_PET			0x643
#define BARK_BITE_WDOG_PET_BIT			BIT(0)

#define WD_CFG					0x651
#define WATCHDOG_TRIGGER_AFP_EN_BIT		BIT(7)
#define BARK_WDOG_INT_EN_BIT			BIT(6)
#define BITE_WDOG_INT_EN_BIT			BIT(5)
#define SFT_AFTER_WDOG_IRQ_MASK			GENMASK(4, 3)
#define WDOG_IRQ_SFT_BIT			BIT(2)
#define WDOG_TIMER_EN_ON_PLUGIN_BIT		BIT(1)
#define WDOG_TIMER_EN_BIT			BIT(0)

#define SNARL_BARK_BITE_WD_CFG			0x653
#define BITE_WDOG_DISABLE_CHARGING_CFG_BIT	BIT(7)
#define SNARL_WDOG_TIMEOUT_MASK			GENMASK(6, 4)
#define BARK_WDOG_TIMEOUT_MASK			GENMASK(3, 2)
#define BITE_WDOG_TIMEOUT_MASK			GENMASK(1, 0)

#define AICL_RERUN_TIME_CFG			0x661
#define AICL_RERUN_TIME_MASK			GENMASK(1, 0)

#define SDP_CURRENT_UA			500000
#define CDP_CURRENT_UA			1500000
#define DCP_CURRENT_UA			1500000
#define CURRENT_MAX_UA			3000000
#define FAST_CHARGE_CURRENT_MAX_UA	8000000
#define APSD_MAX_RETRIES		3
#define TCPM_OFFLINE_POLLS		2
#define DEFAULT_TERM_CURRENT_UA		200000

/* PM8150B current registers use 50 mA steps. */
#define CURRENT_SCALE_FACTOR		50000
/* clang-format on */

enum charger_status {
	TRICKLE_CHARGE = 0,
	PRE_CHARGE,
	FAST_CHARGE,
	FULLON_CHARGE,
	TAPER_CHARGE,
	TERMINATE_CHARGE,
	INHIBIT_CHARGE,
	DISABLE_CHARGE,
};

struct smb5_register {
	u16 addr;
	u8 mask;
	u8 val;
};

/**
 * struct smb5_chip - smb5 chip structure
 * @dev:		Device reference for power_supply
 * @name:		The platform device name
 * @base:		Base address for smb5 registers
 * @regmap:		Register map
 * @batt_info:		Battery data from DT
 * @status_change_work: Worker to handle plug/unplug events
 * @cable_irq:		USB plugin IRQ
 * @wakeup_enabled:	If the cable IRQ will cause a wakeup
 * @usb_in_i_chan:	USB_IN current measurement channel
 * @usb_in_v_chan:	USB_IN voltage measurement channel
 * @chg_psy:		Charger power supply instance
 * @gauge:		Fuel gauge power supply instance
 * @policy_work:	Worker for periodic charging supervision
 * @batt_full:		True when battery reached full cutoff threshold
 * @current_zone:	Currently active temperature zone
 * @lock:		Mutex protecting charger state updates
 * @ready:		True once probing and initial setup complete
 * @has_tcpm:		True if TCPM power supply is specified
 * @apsd_started:	True if APSD detection sequence has been initiated
 * @apsd_retries:	Counter for APSD polling attempts
 * @offline_polls:	Debounce counter for USB-A detection on offline TCPM
 * @user_current_limit:	User-requested maximum input current limit
 * @source_current_limit: Current limit negotiated with source
 * @usb_type:		Detected USB port / charger type
 */
struct smb5_chip {
	struct device *dev;
	const char *name;
	unsigned int base;
	struct regmap *regmap;
	struct power_supply_battery_info *batt_info;

	struct delayed_work status_change_work;
	int cable_irq;
	bool wakeup_enabled;

	struct iio_channel *usb_in_i_chan;
	struct iio_channel *usb_in_v_chan;

	struct power_supply *chg_psy;
	struct power_supply *gauge;
	struct delayed_work policy_work;
	bool batt_full;
	int current_zone;
	struct mutex lock;
	bool ready;
	bool has_tcpm;
	bool apsd_started;
	unsigned int apsd_retries;
	unsigned int offline_polls;
	unsigned int user_current_limit;
	unsigned int source_current_limit;
	enum power_supply_usb_type usb_type;
};

static enum power_supply_property smb5_properties[] = {
	POWER_SUPPLY_PROP_MANUFACTURER,
	POWER_SUPPLY_PROP_MODEL_NAME,
	POWER_SUPPLY_PROP_CURRENT_MAX,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
	POWER_SUPPLY_PROP_CURRENT_NOW,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_VOLTAGE_MAX,
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_USB_TYPE,
	POWER_SUPPLY_PROP_CHARGING_ENABLED,
};

static int smb5_get_prop_usb_online(struct smb5_chip *chip, int *val)
{
	unsigned int stat;
	int rc;

	rc = regmap_read(chip->regmap, chip->base + USBIN_INT_RT_STS_OFFSET, &stat);
	if (rc < 0) {
		dev_err(chip->dev, "Couldn't read USBIN_RT_STS rc=%d\n", rc);
		return rc;
	}

	*val = (stat & USBIN_PLUGIN_RT_STS_BIT) ? 1 : 0;
	return 0;
}

static bool smb5_sink_vbus_present(struct smb5_chip *chip)
{
	unsigned int stat;

	if (regmap_read(chip->regmap, chip->base + USBIN_INT_RT_STS_OFFSET, &stat))
		return false;
	if (!(stat & USBIN_PLUGIN_RT_STS_BIT))
		return false;
	if (regmap_read(chip->regmap, chip->base + TYPE_C_MISC_STATUS, &stat))
		return false;
	return !(stat & TYPEC_SNK_SRC_MODE_BIT);
}

/*
 * Qualcomm "automatic power source detection" aka APSD
 * tells us what type of charger we're connected to.
 */
static int smb5_apsd_get_charger_type(struct smb5_chip *chip, int *val)
{
	unsigned int apsd_stat, stat;
	int usb_online = 0;
	int rc;

	rc = smb5_get_prop_usb_online(chip, &usb_online);
	if (!usb_online) {
		*val = POWER_SUPPLY_USB_TYPE_UNKNOWN;
		return rc;
	}

	rc = regmap_read(chip->regmap, chip->base + APSD_STATUS, &apsd_stat);
	if (rc < 0) {
		dev_err(chip->dev, "Failed to read apsd status, rc = %d", rc);
		return rc;
	}
	if (!(apsd_stat & APSD_DTC_STATUS_DONE_BIT))
		return -EAGAIN;

	rc = regmap_read(chip->regmap, chip->base + APSD_RESULT_STATUS, &stat);
	if (rc < 0) {
		dev_err(chip->dev, "Failed to read apsd result, rc = %d", rc);
		return rc;
	}

	stat &= APSD_RESULT_STATUS_MASK;

	switch (stat) {
	case SDP_CHARGER_BIT:
		*val = POWER_SUPPLY_USB_TYPE_SDP;
		break;
	case CDP_CHARGER_BIT:
		*val = POWER_SUPPLY_USB_TYPE_CDP;
		break;
	case DCP_CHARGER_BIT:
	case OCP_CHARGER_BIT:
	case QC_2P0_BIT:
	case QC_3P0_BIT:
	case DCP_CHARGER_BIT | QC_2P0_BIT:
	case DCP_CHARGER_BIT | QC_3P0_BIT:
		*val = POWER_SUPPLY_USB_TYPE_DCP;
		break;
	default:
		*val = POWER_SUPPLY_USB_TYPE_UNKNOWN;
		break;
	}

	return 0;
}

static int smb5_get_prop_charging_enabled(struct smb5_chip *chip, int *val)
{
	unsigned int charging_enabled;
	int rc = regmap_read(chip->regmap, chip->base + CHARGING_ENABLE_CMD, &charging_enabled);
	if (rc < 0) {
		dev_err(chip->dev, "Failed to read charging enabled status, rc = %d", rc);
		return rc;
	}
	*val = charging_enabled & CHARGING_ENABLE_CMD_BIT ? 1 : 0;
	return 0;
}

static int smb5_get_prop_status(struct smb5_chip *chip, int *val)
{
	unsigned char stat[2];
	int usb_online = 0;
	int rc;

	rc = smb5_get_prop_usb_online(chip, &usb_online);
	if (!usb_online) {
		*val = POWER_SUPPLY_STATUS_DISCHARGING;
		return rc;
	}

	if (chip->batt_full) {
		*val = POWER_SUPPLY_STATUS_FULL;
		return 0;
	}

	rc = regmap_bulk_read(chip->regmap,
			      chip->base + BATTERY_CHARGER_STATUS_1, &stat, 2);
	if (rc < 0) {
		dev_err(chip->dev, "Failed to read charging status ret=%d\n",
			rc);
		return rc;
	}

	if (stat[1] & VBATT_GTET_INHIBIT_BIT) {
		*val = POWER_SUPPLY_STATUS_NOT_CHARGING;
		return 0;
	}

	stat[0] = stat[0] & BATTERY_CHARGER_STATUS_MASK;

	switch (stat[0]) {
	case TRICKLE_CHARGE:
	case PRE_CHARGE:
	case FAST_CHARGE:
	case FULLON_CHARGE:
	case TAPER_CHARGE:
		*val = POWER_SUPPLY_STATUS_CHARGING;
		return rc;
	case DISABLE_CHARGE:
		*val = POWER_SUPPLY_STATUS_NOT_CHARGING;
		return rc;
	case TERMINATE_CHARGE:
	case INHIBIT_CHARGE:
		*val = POWER_SUPPLY_STATUS_FULL;
		return rc;
	default:
		*val = POWER_SUPPLY_STATUS_UNKNOWN;
		return rc;
	}
}

static inline int smb5_get_current_limit(struct smb5_chip *chip,
					 unsigned int *val)
{
	int rc = regmap_read(chip->regmap, chip->base + AICL_STATUS, val);

	if (rc >= 0)
		*val *= CURRENT_SCALE_FACTOR;	
	return rc;
}

static int smb5_set_current_limit(struct smb5_chip *chip, unsigned int val)
{
	unsigned char val_raw;

	if (val > CURRENT_MAX_UA)
		return -EINVAL;
	val_raw = val / CURRENT_SCALE_FACTOR;

	return regmap_write(chip->regmap, chip->base + USBIN_CURRENT_LIMIT_CFG,
			    val_raw);
}

static int smb5_set_charge_current(struct smb5_chip *chip, int current_ua)
{
	if (current_ua <= 0)
		current_ua = 1500000;
	if (current_ua < CURRENT_SCALE_FACTOR ||
	    current_ua > FAST_CHARGE_CURRENT_MAX_UA)
		return -EINVAL;

	return regmap_write(chip->regmap, chip->base + FAST_CHARGE_CURRENT_CFG,
			    current_ua / CURRENT_SCALE_FACTOR);
}

static int smb5_set_float_voltage(struct smb5_chip *chip, int fv_uv)
{
	int val;

	/* Hard safety ceiling: never exceed 4.35 V */
	if (fv_uv > FLOAT_VOLTAGE_CEILING_UV)
		fv_uv = FLOAT_VOLTAGE_CEILING_UV;
	if (fv_uv < FLOAT_VOLTAGE_MIN_UV)
		fv_uv = FLOAT_VOLTAGE_MIN_UV;

	val = (fv_uv - FLOAT_VOLTAGE_MIN_UV) / FLOAT_VOLTAGE_STEP_UV;
	return regmap_update_bits(chip->regmap, chip->base + FLOAT_VOLTAGE_CFG,
				  FLOAT_VOLTAGE_SETTING_MASK, val);
}

static int smb5_get_float_voltage(struct smb5_chip *chip, int *fv_uv)
{
	unsigned int val = 0;
	int rc = regmap_read(chip->regmap, chip->base + FLOAT_VOLTAGE_CFG, &val);

	if (rc < 0)
		return rc;

	*fv_uv = FLOAT_VOLTAGE_MIN_UV + (val & FLOAT_VOLTAGE_SETTING_MASK) * FLOAT_VOLTAGE_STEP_UV;
	return 0;
}

static ssize_t float_voltage_cfg_show(struct device *dev,
				      struct device_attribute *attr,
				      char *buf)
{
	struct power_supply *psy = to_power_supply(dev);
	struct smb5_chip *chip = power_supply_get_drvdata(psy);
	unsigned int val = 0;
	int rc;

	rc = regmap_read(chip->regmap, chip->base + FLOAT_VOLTAGE_CFG, &val);
	if (rc < 0)
		return rc;

	val &= FLOAT_VOLTAGE_SETTING_MASK;
	return sysfs_emit(buf, "0x%02x (%u uV)\n", val,
			  FLOAT_VOLTAGE_MIN_UV + val * FLOAT_VOLTAGE_STEP_UV);
}
static DEVICE_ATTR_RO(float_voltage_cfg);

static struct attribute *smb5_charger_attrs[] = {
	&dev_attr_float_voltage_cfg.attr,
	NULL,
};
ATTRIBUTE_GROUPS(smb5_charger);

static int smb5_set_prop_charging_enabled(struct smb5_chip *chip, unsigned int val)
{
	return regmap_update_bits(chip->regmap, chip->base + CHARGING_ENABLE_CMD,
				  CHARGING_ENABLE_CMD_BIT,
				  val ? CHARGING_ENABLE_CMD_BIT : 0);
}

static void smb5_queue_status_work(struct smb5_chip *chip)
{
	mutex_lock(&chip->lock);
	if (chip->ready)
		mod_delayed_work(system_wq, &chip->status_change_work, 0);
	mutex_unlock(&chip->lock);
}

static void smb5_external_power_changed(struct power_supply *psy)
{
	smb5_queue_status_work(power_supply_get_drvdata(psy));
}

static int smb5_supplier_property(struct smb5_chip *chip,
				  enum power_supply_property prop, int *value)
{
	union power_supply_propval val;
	int ret;

	ret = power_supply_get_property_from_supplier(chip->chg_psy, prop, &val);
	if (!ret)
		*value = val.intval;
	return ret;
}

static int smb5_apply_input_limit(struct smb5_chip *chip, unsigned int current_ua,
				  bool apsd)
{
	int ret;

	if (!current_ua) {
		ret = regmap_update_bits(chip->regmap, chip->base + USBIN_CMD_IL,
					 USBIN_SUSPEND_BIT, USBIN_SUSPEND_BIT);
		if (ret)
			return ret;
	}

	ret = smb5_set_current_limit(chip, current_ua);
	if (ret)
		return ret;
	ret = regmap_update_bits(chip->regmap, chip->base + USBIN_OPTIONS_1_CFG,
				 BC1P2_SRC_DETECT_BIT, apsd ? BC1P2_SRC_DETECT_BIT : 0);
	if (ret)
		return ret;

	ret = regmap_update_bits(chip->regmap, chip->base + USBIN_ICL_OPTIONS,
				 USBIN_MODE_CHG_BIT, USBIN_MODE_CHG_BIT);
	if (ret)
		return ret;
	ret = regmap_update_bits(chip->regmap, chip->base + CMD_ICL_OVERRIDE,
				 ICL_OVERRIDE_BIT, 0);
	if (ret)
		return ret;
	ret = regmap_update_bits(chip->regmap, chip->base + USBIN_LOAD_CFG,
				 ICL_OVERRIDE_AFTER_APSD_BIT, ICL_OVERRIDE_AFTER_APSD_BIT);
	if (ret)
		return ret;

	return regmap_update_bits(chip->regmap, chip->base + USBIN_CMD_IL,
				  USBIN_SUSPEND_BIT, current_ua ? 0 : USBIN_SUSPEND_BIT);
}

static void smb5_status_change_work(struct work_struct *work)
{
	struct smb5_chip *chip = container_of(work, struct smb5_chip,
					      status_change_work.work);
	int online, type = POWER_SUPPLY_USB_TYPE_UNKNOWN, current_ua = 0;
	int voltage_uv, ret;
	bool apsd = false, start_apsd = false, retry = false;

	mutex_lock(&chip->lock);
	if (!chip->ready)
		goto unlock;

	if (chip->has_tcpm) {
		ret = smb5_supplier_property(chip, POWER_SUPPLY_PROP_ONLINE, &online);
		if (ret)
			goto fail;
		if (!online) {
			if (!smb5_sink_vbus_present(chip)) {
				chip->apsd_retries = 0;
				chip->offline_polls = 0;
				goto apply;
			}
			/* Give TCPM time to complete attach debounce */
			if (chip->offline_polls < TCPM_OFFLINE_POLLS) {
				chip->offline_polls++;
				retry = true;
				goto apply;
			}
			/*
			 * External VBUS present without a Type-C partner attach.
			 * A USB-A cable pulling up both CC pins or legacy source:
			 * detect the charger on data lines via BC1.2 APSD.
			 */
			goto legacy;
		}
		chip->offline_polls = 0;
		ret = smb5_supplier_property(chip, POWER_SUPPLY_PROP_CURRENT_NOW,
					     &current_ua);
		if (ret)
			goto fail;
		ret = smb5_supplier_property(chip, POWER_SUPPLY_PROP_USB_TYPE, &type);
		if (ret)
			goto fail;
		ret = smb5_supplier_property(chip, POWER_SUPPLY_PROP_VOLTAGE_NOW,
					     &voltage_uv);
		if (ret)
			goto fail;

		if (current_ua < 0)
			goto apply;
		if (voltage_uv < 4500000 || voltage_uv > 5500000) {
			ret = -ERANGE;
			goto fail;
		}
		if (type == POWER_SUPPLY_USB_TYPE_PD ||
		    type == POWER_SUPPLY_USB_TYPE_PD_PPS ||
		    current_ua > SDP_CURRENT_UA) {
			if (type != POWER_SUPPLY_USB_TYPE_PD &&
			    type != POWER_SUPPLY_USB_TYPE_PD_PPS)
				type = POWER_SUPPLY_USB_TYPE_C;
			chip->apsd_retries = 0;
			goto apply;
		}
	} else {
		ret = smb5_get_prop_usb_online(chip, &online);
		if (ret)
			goto fail;
		if (!online) {
			chip->apsd_retries = 0;
			chip->offline_polls = 0;
			goto apply;
		}
	}

legacy:
	apsd = true;
	current_ua = SDP_CURRENT_UA;
	if (!chip->apsd_started) {
		type = POWER_SUPPLY_USB_TYPE_UNKNOWN;
		start_apsd = true;
		retry = true;
		goto apply;
	}

	ret = smb5_apsd_get_charger_type(chip, &type);
	if (ret == -EAGAIN)
		type = POWER_SUPPLY_USB_TYPE_UNKNOWN;
	else if (ret)
		goto fail;
	else if (type == POWER_SUPPLY_USB_TYPE_CDP)
		current_ua = CDP_CURRENT_UA;
	else if (type == POWER_SUPPLY_USB_TYPE_DCP)
		current_ua = DCP_CURRENT_UA;

	if (chip->apsd_retries < APSD_MAX_RETRIES) {
		chip->apsd_retries++;
		retry = true;
	}

apply:
	chip->source_current_limit = clamp_val(current_ua, 0, CURRENT_MAX_UA);
	ret = smb5_apply_input_limit(chip,
				     min(chip->source_current_limit, chip->user_current_limit),
				     apsd);
	if (ret)
		goto fail;

	if (start_apsd) {
		ret = regmap_update_bits(chip->regmap, chip->base + CMD_APSD,
					 APSD_RERUN_BIT, APSD_RERUN_BIT);
		if (ret)
			goto fail;
		chip->apsd_started = true;
		chip->apsd_retries = 0;
	} else if (!apsd) {
		chip->apsd_started = false;
		chip->apsd_retries = 0;
	}
	chip->usb_type = type;
	if (retry)
		mod_delayed_work(system_wq, &chip->status_change_work, HZ);
	power_supply_changed(chip->chg_psy);
	goto unlock;

fail:
	chip->apsd_started = false;
	chip->apsd_retries = 0;
	chip->offline_polls = 0;
	chip->usb_type = POWER_SUPPLY_USB_TYPE_UNKNOWN;
	if (smb5_sink_vbus_present(chip)) {
		chip->source_current_limit = SDP_CURRENT_UA;
		smb5_apply_input_limit(chip,
				       min(chip->source_current_limit, chip->user_current_limit),
				       false);
	} else {
		chip->source_current_limit = 0;
		regmap_update_bits(chip->regmap, chip->base + USBIN_CMD_IL,
				   USBIN_SUSPEND_BIT, USBIN_SUSPEND_BIT);
	}
	dev_err_ratelimited(chip->dev, "Unable to apply input power limit: %d\n", ret);
	mod_delayed_work(system_wq, &chip->status_change_work, HZ);
unlock:
	mutex_unlock(&chip->lock);
}

struct smb5_temp_zone {
	int min_dc;		/* tenths of degree C (e.g. -20 = -2.0 C) */
	int fv_uv;		/* target float voltage */
	int fcc_ua;		/* fast charge current */
	int full_uv;		/* cell voltage threshold for full */
	int recharge_uv;	/* recharge delta below float voltage */
};

#define ZONE_TOO_COLD		-1
#define ZONE_COLD		0
#define ZONE_COOL		1
#define ZONE_NORMAL		2
#define ZONE_WARM		3
#define ZONE_TOO_HOT		4

static const struct smb5_temp_zone smb5_zones[] = {
	{ -20, 3980000,  300000, 3980000, 400000 }, /* -2.0C to 0.0C: 300 mA, 3.98 V */
	{   0, 4350000, 1200000, 4340000, 200000 }, /*  0.0C to 5.0C: 1.2 A, 4.35 V */
	{  50, 4350000, 2000000, 4340000, 200000 }, /*  5.0C to 45.0C: 2.0 A, 4.35 V */
	{ 450, 4130000, 1100000, 4100000, 200000 }, /* 45.0C to 50.0C: 1.1 A, 4.13 V */
};

#define POLICY_FALLBACK_FV_UV	3980000
#define POLICY_FALLBACK_FCC_UA	500000
#define POLICY_HARD_STOP_UV	4350000
#define POLICY_HARD_STOP_MAX_UV	4360000
#define POLICY_ITERM_UA		230000
#define POLICY_INTERVAL		(5 * HZ)

static void smb5_policy_work(struct work_struct *work)
{
	struct smb5_chip *chip = container_of(work, struct smb5_chip, policy_work.work);
	const struct smb5_temp_zone *z = NULL;
	int temp = 0, vbat = 0, ibat = 0, usb_online = 0, gauge_status = 0;
	int rc, zone = ZONE_NORMAL, max_fcc, target_fv;
	bool gauge_ok = false;

	mutex_lock(&chip->lock);
	if (!chip->ready)
		goto unlock;

	/* Find fuel gauge if not already attached */
	if (!chip->gauge) {
		chip->gauge = power_supply_get_by_reference(dev_fwnode(chip->dev),
							    "qcom,fuel-gauge");
		if (IS_ERR_OR_NULL(chip->gauge))
			chip->gauge = power_supply_get_by_name("bq27411-0");
		if (IS_ERR_OR_NULL(chip->gauge))
			chip->gauge = NULL;
		else
			dev_info(chip->dev, "charging supervisor attached to fuel gauge %s\n",
				 chip->gauge->desc->name);
	}

	smb5_get_prop_usb_online(chip, &usb_online);

	/* Read fuel gauge properties */
	if (chip->gauge) {
		union power_supply_propval val;

		rc = power_supply_get_property(chip->gauge, POWER_SUPPLY_PROP_TEMP, &val);
		if (!rc) {
			temp = val.intval;
			rc = power_supply_get_property(chip->gauge, POWER_SUPPLY_PROP_VOLTAGE_NOW, &val);
			if (!rc) {
				vbat = val.intval;
				rc = power_supply_get_property(chip->gauge, POWER_SUPPLY_PROP_CURRENT_NOW, &val);
				if (!rc) {
					ibat = val.intval;
					gauge_ok = (temp >= -400 && temp <= 1000 &&
						    vbat >= 2000000 && vbat <= 5000000);
				}
			}
		}
		if (!power_supply_get_property(chip->gauge, POWER_SUPPLY_PROP_STATUS, &val))
			gauge_status = val.intval;
	}

	if (!gauge_ok) {
		/* Fallback safe limits if fuel gauge unavailable or readings invalid */
		smb5_set_float_voltage(chip, POLICY_FALLBACK_FV_UV);
		smb5_set_charge_current(chip, POLICY_FALLBACK_FCC_UA);
		goto pet_watchdog;
	}

	/* Temperature zone classification */
	if (temp < -20) {
		zone = ZONE_TOO_COLD;
	} else if (temp < 0) {
		zone = ZONE_COLD;
	} else if (temp < 50) {
		zone = ZONE_COOL;
	} else if (temp <= 450) {
		zone = ZONE_NORMAL;
	} else if (temp <= 500) {
		zone = ZONE_WARM;
	} else {
		zone = ZONE_TOO_HOT;
	}

	/* Temperature protection cutoff */
	if (zone == ZONE_TOO_COLD || zone == ZONE_TOO_HOT) {
		if (chip->current_zone != zone)
			dev_warn(chip->dev, "battery temperature %d.%d C out of range, charging disabled\n",
				 temp / 10, abs(temp % 10));
		smb5_set_prop_charging_enabled(chip, 0);
		chip->current_zone = zone;
		goto pet_watchdog;
	}

	z = &smb5_zones[zone];
	target_fv = z->fv_uv;
	if (chip->batt_info && chip->batt_info->voltage_max_design_uv > 0)
		target_fv = min(target_fv, chip->batt_info->voltage_max_design_uv);
	if (target_fv > FLOAT_VOLTAGE_CEILING_UV)
		target_fv = FLOAT_VOLTAGE_CEILING_UV;

	max_fcc = z->fcc_ua;
	if (chip->batt_info && chip->batt_info->constant_charge_current_max_ua > 0)
		max_fcc = min(max_fcc, chip->batt_info->constant_charge_current_max_ua);

	if (chip->current_zone != zone) {
		dev_info(chip->dev, "temperature zone %d -> %d (%d.%d C), float %d uV, fcc %d uA\n",
			 chip->current_zone, zone, temp / 10, abs(temp % 10), target_fv, max_fcc);
		chip->current_zone = zone;
	}

	smb5_set_float_voltage(chip, target_fv);
	smb5_set_charge_current(chip, max_fcc);

	/* Hard voltage stop and full termination */
	if (vbat >= POLICY_HARD_STOP_MAX_UV ||
	    (vbat >= target_fv && ibat <= POLICY_ITERM_UA) ||
	    gauge_status == POWER_SUPPLY_STATUS_FULL) {
		if (!chip->batt_full) {
			dev_info(chip->dev, "battery full/cutoff reached at %d uV, %d uA, charging stopped\n",
				 vbat, ibat);
			chip->batt_full = true;
			smb5_set_prop_charging_enabled(chip, 0);
			power_supply_changed(chip->chg_psy);
		}
	} else if (chip->batt_full && vbat < target_fv - z->recharge_uv) {
		dev_info(chip->dev, "battery discharged to %d uV, resuming charging\n", vbat);
		chip->batt_full = false;
		if (usb_online)
			smb5_set_prop_charging_enabled(chip, 1);
		power_supply_changed(chip->chg_psy);
	}

pet_watchdog:
	/* Pet the PMIC charger watchdog */
	regmap_write(chip->regmap, chip->base + BARK_BITE_WDOG_PET, BARK_BITE_WDOG_PET_BIT);
	schedule_delayed_work(&chip->policy_work, POLICY_INTERVAL);

unlock:
	mutex_unlock(&chip->lock);
}

static void smb5_stop(void *data)
{
	struct smb5_chip *chip = data;

	mutex_lock(&chip->lock);
	chip->ready = false;
	mutex_unlock(&chip->lock);
	cancel_delayed_work_sync(&chip->status_change_work);
	cancel_delayed_work_sync(&chip->policy_work);
	smb5_set_prop_charging_enabled(chip, 0);
	regmap_update_bits(chip->regmap, chip->base + USBIN_CMD_IL,
			   USBIN_SUSPEND_BIT, USBIN_SUSPEND_BIT);
}

static int smb5_get_iio_chan(struct smb5_chip *chip, struct iio_channel *chan,
			     int *val)
{
	int rc, usb_online = 0;

	rc = smb5_get_prop_usb_online(chip, &usb_online);
	if (rc < 0)
		return rc;
	if (!usb_online) {
		*val = 0;
		return 0;
	}

	if (IS_ERR(chan)) {
		dev_err(chip->dev, "Failed to chan, err = %li\n", PTR_ERR(chan));
		return PTR_ERR(chan);
	}

	return iio_read_channel_processed(chan, val);
}

static int smb5_get_prop_health(struct smb5_chip *chip, int *val)
{
	int rc;
	unsigned int stat;

	rc = regmap_read(chip->regmap, chip->base + BATTERY_CHARGER_STATUS_2,
			 &stat);
	if (rc < 0) {
		dev_err(chip->dev, "Couldn't read charger status rc=%d\n", rc);
		return rc;
	}

	if (stat & CHARGER_ERROR_STATUS_BAT_OV_BIT) {
		dev_err(chip->dev, "battery over-voltage\n");
		*val = POWER_SUPPLY_HEALTH_OVERVOLTAGE;
		return 0;
	}

	rc = regmap_read(chip->regmap, chip->base + BATTERY_CHARGER_STATUS_7_REG,
			 &stat);
	if (rc < 0) {
		dev_err(chip->dev, "Couldn't read charger status 7 rc=%d\n", rc);
		return rc;
	}

	if (stat & BAT_TEMP_STATUS_TOO_COLD_BIT)
		*val = POWER_SUPPLY_HEALTH_COLD;
	else if (stat & BAT_TEMP_STATUS_TOO_HOT_BIT)
		*val = POWER_SUPPLY_HEALTH_OVERHEAT;
	else if (stat & BAT_TEMP_STATUS_COLD_SOFT_BIT)
		*val = POWER_SUPPLY_HEALTH_COOL;
	else if (stat & BAT_TEMP_STATUS_HOT_SOFT_BIT)
		*val = POWER_SUPPLY_HEALTH_WARM;
	else
		*val = POWER_SUPPLY_HEALTH_GOOD;

	return 0;
}

static int smb5_get_property(struct power_supply *psy,
			     enum power_supply_property psp,
			     union power_supply_propval *val)
{
	struct smb5_chip *chip = power_supply_get_drvdata(psy);
	unsigned int raw;
	int ret;

	switch (psp) {
	case POWER_SUPPLY_PROP_MANUFACTURER:
		val->strval = "Qualcomm";
		return 0;
	case POWER_SUPPLY_PROP_MODEL_NAME:
		val->strval = chip->name;
		return 0;
	case POWER_SUPPLY_PROP_CURRENT_MAX:
		return smb5_get_current_limit(chip, &val->intval);
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		ret = regmap_read(chip->regmap, chip->base + USBIN_CURRENT_LIMIT_CFG, &raw);
		if (!ret)
			val->intval = raw * CURRENT_SCALE_FACTOR;
		return ret;
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		ret = smb5_get_iio_chan(chip, chip->usb_in_i_chan, &val->intval);
		/* The current-sense channel is 0.2 V/A, reported in microvolts */
		if (!ret)
			val->intval *= 5;
		return ret;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		return smb5_get_iio_chan(chip, chip->usb_in_v_chan,
					 &val->intval);
	case POWER_SUPPLY_PROP_VOLTAGE_MAX:
		return smb5_get_float_voltage(chip, &val->intval);
	case POWER_SUPPLY_PROP_ONLINE:
		return smb5_get_prop_usb_online(chip, &val->intval);
	case POWER_SUPPLY_PROP_STATUS:
		return smb5_get_prop_status(chip, &val->intval);
	case POWER_SUPPLY_PROP_HEALTH:
		return smb5_get_prop_health(chip, &val->intval);
	case POWER_SUPPLY_PROP_USB_TYPE:
		val->intval = READ_ONCE(chip->usb_type);
		return 0;
	case POWER_SUPPLY_PROP_CHARGING_ENABLED:
		return smb5_get_prop_charging_enabled(chip, &val->intval);
	default:
		dev_err(chip->dev, "invalid property: %d\n", psp);
		return -EINVAL;
	}
}

static int smb5_set_property(struct power_supply *psy,
			     enum power_supply_property psp,
			     const union power_supply_propval *val)
{
	struct smb5_chip *chip = power_supply_get_drvdata(psy);
	int ret = 0;

	mutex_lock(&chip->lock);
	if (!chip->ready) {
		mutex_unlock(&chip->lock);
		return -EAGAIN;
	}

	switch (psp) {
	case POWER_SUPPLY_PROP_CURRENT_MAX:
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		if (val->intval < 0 || val->intval > CURRENT_MAX_UA) {
			ret = -EINVAL;
			break;
		}
		chip->user_current_limit = val->intval;
		mod_delayed_work(system_wq, &chip->status_change_work, 0);
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_MAX:
		ret = smb5_set_float_voltage(chip, val->intval);
		break;
	case POWER_SUPPLY_PROP_CHARGING_ENABLED:
		ret = smb5_set_prop_charging_enabled(chip, val->intval);
		break;
	default:
		dev_err(chip->dev, "No setter for property: %d\n", psp);
		ret = -EINVAL;
		break;
	}

	mutex_unlock(&chip->lock);
	return ret;
}

static int smb5_property_is_writable(struct power_supply *psy,
				     enum power_supply_property psp)
{
	switch (psp) {
	case POWER_SUPPLY_PROP_CURRENT_MAX:
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
	case POWER_SUPPLY_PROP_VOLTAGE_MAX:
	case POWER_SUPPLY_PROP_CHARGING_ENABLED:
		return 1;
	default:
		return 0;
	}
}

static irqreturn_t smb5_handle_batt_overvoltage(int irq, void *data)
{
	struct smb5_chip *chip = data;
	unsigned int status;

	regmap_read(chip->regmap, chip->base + BATTERY_CHARGER_STATUS_2,
		    &status);

	if (status & CHARGER_ERROR_STATUS_BAT_OV_BIT) {
		/* The hardware stops charging automatically */
		dev_err(chip->dev, "battery overvoltage detected\n");
		power_supply_changed(chip->chg_psy);
	}

	return IRQ_HANDLED;
}

static irqreturn_t smb5_handle_usb_plugin(int irq, void *data)
{
	struct smb5_chip *chip = data;

	mutex_lock(&chip->lock);
	chip->apsd_started = false;
	chip->apsd_retries = 0;
	if (chip->ready)
		mod_delayed_work(system_wq, &chip->status_change_work, 0);
	mutex_unlock(&chip->lock);
	power_supply_changed(chip->chg_psy);

	return IRQ_HANDLED;
}

static irqreturn_t smb5_handle_usb_source_change(int irq, void *data)
{
	struct smb5_chip *chip = data;

	smb5_queue_status_work(chip);

	return IRQ_HANDLED;
}

static irqreturn_t smb5_handle_usb_icl_change(int irq, void *data)
{
	struct smb5_chip *chip = data;

	power_supply_changed(chip->chg_psy);

	return IRQ_HANDLED;
}

static irqreturn_t smb5_handle_wdog_bark(int irq, void *data)
{
	struct smb5_chip *chip = data;
	int rc;

	power_supply_changed(chip->chg_psy);

	rc = regmap_write(chip->regmap, BARK_BITE_WDOG_PET,
			  BARK_BITE_WDOG_PET_BIT);
	if (rc < 0)
		dev_err(chip->dev, "Couldn't pet the dog rc=%d\n", rc);

	return IRQ_HANDLED;
}

static const struct power_supply_desc smb5_psy_desc = {
	.name = "pm8150b_charger",
	.type = POWER_SUPPLY_TYPE_USB,
	.usb_types = BIT(POWER_SUPPLY_USB_TYPE_SDP) |
		     BIT(POWER_SUPPLY_USB_TYPE_CDP) |
		     BIT(POWER_SUPPLY_USB_TYPE_DCP) |
		     BIT(POWER_SUPPLY_USB_TYPE_C) |
		     BIT(POWER_SUPPLY_USB_TYPE_PD) |
		     BIT(POWER_SUPPLY_USB_TYPE_PD_PPS) |
		     BIT(POWER_SUPPLY_USB_TYPE_UNKNOWN),
	.properties = smb5_properties,
	.num_properties = ARRAY_SIZE(smb5_properties),
	.get_property = smb5_get_property,
	.set_property = smb5_set_property,
	.property_is_writeable = smb5_property_is_writable,
	.external_power_changed = smb5_external_power_changed,
};

/* Init sequence derived from vendor downstream driver */
static const struct smb5_register smb5_init_seq[] = {
	{ .addr = CHARGING_ENABLE_CMD, .mask = CHARGING_ENABLE_CMD_BIT, .val = 0 },
	{ .addr = USBIN_CMD_IL, .mask = USBIN_SUSPEND_BIT, .val = 0 },
	{ .addr = USBIN_CURRENT_LIMIT_CFG, .mask = USBIN_CURRENT_LIMIT_MASK,
	  .val = SDP_CURRENT_UA / CURRENT_SCALE_FACTOR },
	{ .addr = AICL_RERUN_TIME_CFG, .mask = AICL_RERUN_TIME_MASK, .val = 0 },
	{ .addr = TYPE_C_CFG, .mask = BC1P2_START_ON_CC_BIT, .val = 0 },
	{ .addr = OTG_CFG, .mask = OTG_EN_SRC_CFG_BIT, .val = 0 },
	{ .addr = CHARGE_RCHG_SOC_THRESHOLD_CFG_REG,
	  .mask = CHARGE_RCHG_SOC_THRESHOLD_CFG_MASK,
	  .val = 98 },
	{ .addr = USBIN_OPTIONS_1_CFG,
	  .mask = BC1P2_SRC_DETECT_BIT | HVDCP_AUTH_ALG_EN_CFG_BIT |
		  HVDCP_AUTONOMOUS_MODE_EN_CFG_BIT | HVDCP_EN_BIT |
		  HVDCP_NO_AUTH_QC3_CFG_BIT,
	  .val = 0 },
	{ .addr = USBIN_ICL_OPTIONS,
	  .mask = USBIN_MODE_CHG_BIT,
	  .val = USBIN_MODE_CHG_BIT },
	{ .addr = CMD_ICL_OVERRIDE,
	  .mask = ICL_OVERRIDE_BIT,
	  .val = 0 },
	{ .addr = USBIN_LOAD_CFG,
	  .mask = ICL_OVERRIDE_AFTER_APSD_BIT,
	  .val = 0 },
	{ .addr = SNARL_BARK_BITE_WD_CFG, .mask = 0xff, .val = 0 },
	{ .addr = WD_CFG,
	  .mask = WATCHDOG_TRIGGER_AFP_EN_BIT | WDOG_TIMER_EN_ON_PLUGIN_BIT |
		  BARK_WDOG_INT_EN_BIT,
	  .val = 0 },
	{ .addr = USBIN_AICL_OPTIONS_CFG,
	  .mask = USBIN_AICL_PERIODIC_RERUN_EN_BIT | USBIN_AICL_ADC_EN_BIT
			| USBIN_AICL_EN_BIT | SUSPEND_ON_COLLAPSE_USBIN_BIT,
	  .val = USBIN_AICL_PERIODIC_RERUN_EN_BIT | USBIN_AICL_ADC_EN_BIT
			| USBIN_AICL_EN_BIT | SUSPEND_ON_COLLAPSE_USBIN_BIT },
	/* Terminate on the charger's own analog current sense */
	{ .addr = CHGR_ENG_CHARGING_CFG,
	  .mask = CHGR_ITERM_USE_ANALOG_BIT,
	  .val = CHGR_ITERM_USE_ANALOG_BIT },
};

static int smb5_init_hw(struct smb5_chip *chip)
{
	int rc, i;
	for (i = 0; i < ARRAY_SIZE(smb5_init_seq); i++) {
		dev_dbg(chip->dev, "%d: Writing 0x%02x to 0x%02x\n", i,
			smb5_init_seq[i].val, smb5_init_seq[i].addr);
		rc = regmap_update_bits(chip->regmap,
					chip->base + smb5_init_seq[i].addr,
					smb5_init_seq[i].mask,
					smb5_init_seq[i].val);
		if (rc < 0)
			return dev_err_probe(chip->dev, rc,
					     "%s: init command %d failed\n",
					     __func__, i);
	}
	return 0;
}

static int smb5_init_irq(struct smb5_chip *chip, int *irq, const char *name,
			 irqreturn_t (*handler)(int irq, void *data))
{
	int irqnum;
	int rc;

	irqnum = platform_get_irq_byname(to_platform_device(chip->dev), name);
	if (irqnum < 0)
		return irqnum;

	rc = devm_request_threaded_irq(chip->dev, irqnum, NULL, handler,
				       IRQF_ONESHOT, name, chip);
	if (rc < 0)
		return dev_err_probe(chip->dev, rc, "Couldn't request irq %s\n",
				     name);

	if (irq)
		*irq = irqnum;

	return 0;
}

static int smb5_probe(struct platform_device *pdev)
{
	struct power_supply_config supply_config = {};
	struct power_supply_desc *desc;
	struct smb5_chip *chip;
	int rc, irq, fv_uv, iterm_ua;

	chip = devm_kzalloc(&pdev->dev, sizeof(*chip), GFP_KERNEL);
	if (!chip)
		return -ENOMEM;

	chip->dev = &pdev->dev;
	chip->name = pdev->name;
	mutex_init(&chip->lock);
	chip->has_tcpm = device_property_present(chip->dev, "power-supplies");
	chip->user_current_limit = CURRENT_MAX_UA;

	chip->regmap = dev_get_regmap(pdev->dev.parent, NULL);
	if (!chip->regmap)
		return dev_err_probe(chip->dev, -ENODEV,
				     "failed to locate the regmap\n");

	rc = device_property_read_u32(chip->dev, "reg", &chip->base);
	if (rc < 0)
		return dev_err_probe(chip->dev, rc,
				     "Couldn't read base address\n");

	chip->usb_in_v_chan = devm_iio_channel_get(chip->dev, "usb_in_v_div_16");
	if (IS_ERR(chip->usb_in_v_chan))
		return dev_err_probe(chip->dev, PTR_ERR(chip->usb_in_v_chan),
				     "Couldn't get usb_in_v_div_16 IIO channel\n");

	chip->usb_in_i_chan = devm_iio_channel_get(chip->dev, "usb_in_i_uv");
	if (IS_ERR(chip->usb_in_i_chan)) {
		return dev_err_probe(chip->dev, PTR_ERR(chip->usb_in_i_chan),
				     "Couldn't get usb_in_i_uv IIO channel\n");
	}

	rc = smb5_init_hw(chip);
	if (rc < 0)
		return rc;

	supply_config.drv_data = chip;
	supply_config.fwnode = pdev->dev.fwnode;
	supply_config.attr_grp = smb5_charger_groups;

	desc = devm_kzalloc(chip->dev, sizeof(smb5_psy_desc), GFP_KERNEL);
	if (!desc)
		return -ENOMEM;
	memcpy(desc, &smb5_psy_desc, sizeof(smb5_psy_desc));
	desc->name =
		devm_kasprintf(chip->dev, GFP_KERNEL, "%s-charger",
			       (const char *)device_get_match_data(chip->dev));
	if (!desc->name)
		return -ENOMEM;

	chip->chg_psy =
		devm_power_supply_register(chip->dev, desc, &supply_config);
	if (IS_ERR(chip->chg_psy))
		return dev_err_probe(chip->dev, PTR_ERR(chip->chg_psy),
				     "failed to register power supply\n");

	rc = power_supply_get_battery_info(chip->chg_psy, &chip->batt_info);
	if (rc)
		return dev_err_probe(chip->dev, rc,
				     "Failed to get battery info\n");

	INIT_DELAYED_WORK(&chip->status_change_work, smb5_status_change_work);
	INIT_DELAYED_WORK(&chip->policy_work, smb5_policy_work);
	rc = devm_add_action_or_reset(chip->dev, smb5_stop, chip);
	if (rc)
		return rc;

	fv_uv = chip->batt_info->voltage_max_design_uv;
	if (fv_uv < FLOAT_VOLTAGE_MIN_UV || fv_uv > FLOAT_VOLTAGE_MAX_UV)
		return dev_err_probe(chip->dev, -EINVAL,
				     "Invalid battery voltage %d uV\n", fv_uv);
	if (fv_uv > FLOAT_VOLTAGE_CEILING_UV)
		fv_uv = FLOAT_VOLTAGE_CEILING_UV;
	rc = smb5_set_float_voltage(chip, fv_uv);
	if (rc < 0)
		return dev_err_probe(chip->dev, rc, "Couldn't set vbat max\n");
	dev_info(chip->dev, "float voltage %d uV (reg 0x%02x)\n", fv_uv,
		 (fv_uv - FLOAT_VOLTAGE_MIN_UV) / FLOAT_VOLTAGE_STEP_UV);

	rc = smb5_set_charge_current(chip,
				     chip->batt_info->constant_charge_current_max_ua);
	if (rc)
		return dev_err_probe(chip->dev, rc, "Couldn't set battery current limit\n");

	/* Configure termination current threshold and analog current-sense termination */
	iterm_ua = chip->batt_info->charge_term_current_ua > 0 ?
		   chip->batt_info->charge_term_current_ua : DEFAULT_TERM_CURRENT_UA;
	rc = regmap_update_bits(chip->regmap,
				chip->base + TCCC_CHARGE_CURRENT_TERMINATION_CFG,
				TCCC_CHARGE_CURRENT_TERMINATION_MASK,
				iterm_ua / CURRENT_SCALE_FACTOR);
	if (rc < 0)
		return dev_err_probe(chip->dev, rc, "Couldn't set charge termination current\n");

	rc = regmap_update_bits(chip->regmap,
				chip->base + CHGR_ENG_CHARGING_CFG,
				CHGR_ITERM_USE_ANALOG_BIT,
				CHGR_ITERM_USE_ANALOG_BIT);
	if (rc < 0)
		return dev_err_probe(chip->dev, rc, "Couldn't set analog termination\n");

	rc = smb5_init_irq(chip, &irq, "bat-ov", smb5_handle_batt_overvoltage);
	if (rc < 0)
		return rc;

	rc = smb5_init_irq(chip, &chip->cable_irq, "usbin-plugin",
			   smb5_handle_usb_plugin);
	if (rc < 0)
		return rc;

	rc = smb5_init_irq(chip, &irq, "usbin-icl-change",
			   smb5_handle_usb_icl_change);
	if (rc < 0)
		return rc;

	irq = platform_get_irq_byname_optional(pdev, "usbin-src-change");
	if (irq >= 0) {
		rc = devm_request_threaded_irq(chip->dev, irq, NULL,
					       smb5_handle_usb_source_change,
					       IRQF_ONESHOT, "usbin-src-change", chip);
		if (rc)
			return dev_err_probe(chip->dev, rc,
					     "Couldn't request source-change IRQ\n");
	} else if (irq != -ENXIO) {
		return irq;
	}

	rc = smb5_init_irq(chip, &irq, "wdog-bark", smb5_handle_wdog_bark);
	if (rc < 0)
		return rc;

	rc = devm_pm_set_wake_irq(chip->dev, chip->cable_irq);
	if (rc < 0)
		return dev_err_probe(chip->dev, rc, "Couldn't set wake irq\n");

	platform_set_drvdata(pdev, chip);

	rc = smb5_set_prop_charging_enabled(chip, 1);
	if (rc)
		return rc;

	mutex_lock(&chip->lock);
	chip->ready = true;
	mutex_unlock(&chip->lock);
	smb5_queue_status_work(chip);
	schedule_delayed_work(&chip->policy_work, 0);

	return 0;
}

static const struct of_device_id smb5_match_id_table[] = {
	{ .compatible = "qcom,pm8150b-charger", .data = "pm8150b" },
	{ /* sentinal */ }
};
MODULE_DEVICE_TABLE(of, smb5_match_id_table);

static struct platform_driver qcom_spmi_smb5 = {
	.probe = smb5_probe,
	.driver = {
		.name = "qcom-pm8150b-charger",
		.of_match_table = smb5_match_id_table,
		},
};

module_platform_driver(qcom_spmi_smb5);

MODULE_AUTHOR("Caleb Connolly <caleb.connolly@linaro.org>");
MODULE_DESCRIPTION("Qualcomm SMB5 Charger Driver");
MODULE_LICENSE("GPL");
