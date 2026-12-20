// SPDX-License-Identifier: GPL-2.0
// Copyright (c) 2012-2017, The Linux Foundation. All rights reserved.
// Copyright (c) 2020, Stephan Gerhold

#include <linux/dma-mapping.h>
#include <linux/mhi.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <sound/soc.h>
#include <dt-bindings/sound/qcom,q6afe.h>
#include <dt-bindings/sound/qcom,q6voice.h>
#include "q6mvm.h"
#include "q6voice.h"

#define DRV_NAME	"q6voice-dai"

/*
 * With an external modem on PCIe (e.g. SDX55 next to SM8250) the ADSP exchanges
 * voice packets with the modem through a small mailbox in DDR. The ADSP needs
 * its address as seen from itself and from PCIe, and the PCIe link has to stay
 * active while a call runs. The MHI channel AUDIO_VOICE_0 is an offload channel
 * only used for this.
 */
struct q6voice_mailbox {
	struct device *dev;
	phys_addr_t phys;
	size_t size;
	dma_addr_t adsp_addr;
	dma_addr_t adsp_dma;
	dma_addr_t pcie_addr;
	struct mhi_device *mhi_dev;
	bool configured;
	unsigned int votes;
	/* Protect everything above */
	struct mutex lock;
};

static struct q6voice_mailbox q6voice_mbox = {
	.lock = __MUTEX_INITIALIZER(q6voice_mbox.lock),
};

static int q6voice_mailbox_get(void)
{
	struct q6voice_mailbox *mb = &q6voice_mbox;
	int ret = 0;

	mutex_lock(&mb->lock);
	if (!mb->dev) {
		ret = -ENODEV;
		goto out;
	}

	if (!mb->mhi_dev) {
		ret = -ENOLINK;
		dev_warn(mb->dev, "no PCIe voice channel, modem not up?\n");
		goto out;
	}

	if (!mb->votes) {
		ret = mhi_device_get_sync(mb->mhi_dev);
		if (ret) {
			dev_err(mb->dev, "failed to vote for PCIe: %d\n", ret);
			goto out;
		}
	}
	mb->votes++;

	if (!mb->configured) {
		ret = q6mvm_set_mailbox(mb->adsp_addr, mb->pcie_addr, mb->size);
		if (ret) {
			if (!--mb->votes)
				mhi_device_put(mb->mhi_dev);
			dev_err(mb->dev, "failed to set mailbox: %d\n", ret);
		} else {
			mb->configured = true;
		}
	}

out:
	mutex_unlock(&mb->lock);
	return ret;
}

static void q6voice_mailbox_put(void)
{
	struct q6voice_mailbox *mb = &q6voice_mbox;

	mutex_lock(&mb->lock);
	if (mb->mhi_dev && mb->votes && !--mb->votes)
		mhi_device_put(mb->mhi_dev);
	mutex_unlock(&mb->lock);
}

static int q6voice_mhi_probe(struct mhi_device *mhi_dev,
			     const struct mhi_device_id *id)
{
	struct q6voice_mailbox *mb = &q6voice_mbox;
	struct device *pcie_dev = mhi_dev->mhi_cntrl->cntrl_dev;
	int ret = 0;

	mutex_lock(&mb->lock);
	if (mb->mhi_dev) {
		ret = -EBUSY;
		goto out;
	}
	if (!mb->dev) {
		ret = -EPROBE_DEFER;
		goto out;
	}

	mb->pcie_addr = dma_map_resource(pcie_dev, mb->phys, mb->size,
					 DMA_BIDIRECTIONAL, 0);
	if (dma_mapping_error(pcie_dev, mb->pcie_addr)) {
		ret = -ENOMEM;
		goto out;
	}

	mb->mhi_dev = mhi_dev;
	mb->configured = false;
	mb->votes = 0;
out:
	mutex_unlock(&mb->lock);
	return ret;
}

static void q6voice_mhi_remove(struct mhi_device *mhi_dev)
{
	struct q6voice_mailbox *mb = &q6voice_mbox;

	mutex_lock(&mb->lock);
	dma_unmap_resource(mhi_dev->mhi_cntrl->cntrl_dev, mb->pcie_addr,
			   mb->size, DMA_BIDIRECTIONAL, 0);
	mb->mhi_dev = NULL;
	mb->configured = false;
	mb->votes = 0;
	mutex_unlock(&mb->lock);
}

static const struct mhi_device_id q6voice_mhi_match[] = {
	{ .chan = "AUDIO_VOICE_0" },
	{}
};

static struct mhi_driver q6voice_mhi_driver = {
	.id_table = q6voice_mhi_match,
	.probe = q6voice_mhi_probe,
	.remove = q6voice_mhi_remove,
	.driver = {
		.name = "q6voice_mhi",
	},
};

static void rmx_mailbox_release(void *data)
{
	struct q6voice_mailbox *mb = data;

	mutex_lock(&mb->lock);
	mb->configured = false;
	dma_unmap_resource(mb->dev, mb->adsp_dma, mb->size, DMA_BIDIRECTIONAL, 0);
	mb->dev = NULL;
	mutex_unlock(&mb->lock);
}

static int q6voice_mailbox_init(struct device *dev)
{
	struct q6voice_mailbox *mb = &q6voice_mbox;
	struct of_phandle_args args;
	struct reserved_mem *rmem;
	struct device_node *np;
	dma_addr_t addr, first;
	u64 sid;

	np = of_parse_phandle(dev->of_node, "memory-region", 0);
	if (!np)
		return -EINVAL;
	rmem = of_reserved_mem_lookup(np);
	of_node_put(np);
	if (!rmem || rmem->size != 0x20000 ||
		!IS_ALIGNED(rmem->base, 0x400000) ||
		rmem->base > U32_MAX - (rmem->size - 1))
		return -EINVAL;
	if (of_parse_phandle_with_args(dev->of_node, "iommus", "#iommu-cells", 0, &args))
		return -EINVAL;
	of_node_put(args.np);
	if (args.args_count != 2 || args.args[0] != 0x1801 || args.args[1])
		return -EINVAL;
	sid = args.args[0] & 0xf;

	mutex_lock(&mb->lock);
	if (mb->dev || (mb->mhi_dev && mb->phys != rmem->base)) {
		mutex_unlock(&mb->lock);
		return -EBUSY;
	}
	mb->phys = rmem->base;
	mb->size = rmem->size;
	addr = dma_map_resource(dev, mb->phys, mb->size, DMA_BIDIRECTIONAL, 0);
	if (dma_mapping_error(dev, addr))
		goto fail;
	/* Keep the exclusive end out of the ADSP context bits. Retry once
	 * while the highest IOVA is occupied, then release the first mapping. */
	if (addr > U32_MAX - mb->size) {
		first = addr;
		addr = dma_map_resource(dev, mb->phys, mb->size, DMA_BIDIRECTIONAL, 0);
		dma_unmap_resource(dev, first, mb->size, DMA_BIDIRECTIONAL, 0);
		if (dma_mapping_error(dev, addr))
			goto fail;
		if (addr > U32_MAX - mb->size) {
			dma_unmap_resource(dev, addr, mb->size, DMA_BIDIRECTIONAL, 0);
			goto fail;
		}
	}
	mb->adsp_dma = addr;
	mb->adsp_addr = addr | (sid << 32);
	mb->dev = dev;
	mutex_unlock(&mb->lock);
	return devm_add_action_or_reset(dev, rmx_mailbox_release, mb);
fail:
	mutex_unlock(&mb->lock);
	return -ERANGE;
}

static int q6voice_dai_startup(struct snd_pcm_substream *substream,
			       struct snd_soc_dai *dai)
{
	struct q6voice *v = snd_soc_dai_get_drvdata(dai);
	int ret;

	ret = q6voice_mailbox_get();
	if (ret)
		return ret;

	ret = q6voice_start(v, Q6VOICE_PATH_VOICE, substream->stream);
	if (ret)
		q6voice_mailbox_put();

	return ret;
}

static void q6voice_dai_shutdown(struct snd_pcm_substream *substream,
				 struct snd_soc_dai *dai)
{
	struct q6voice *v = snd_soc_dai_get_drvdata(dai);

	q6voice_stop(v, Q6VOICE_PATH_VOICE, substream->stream);
	q6voice_mailbox_put();
}

static struct snd_soc_dai_ops q6voice_dai_ops = {
	.startup = q6voice_dai_startup,
	.shutdown = q6voice_dai_shutdown,
};

static struct snd_soc_dai_driver q6voice_dais[] = {
	{
		.id = CS_VOICE,
		.name = "CS-VOICE",
		/* The constraints here are not really meaningful... */
		.playback = {
			.stream_name =	"CS-VOICE Playback",
			.formats =	SNDRV_PCM_FMTBIT_S16_LE,
			.rates =	SNDRV_PCM_RATE_8000,
			.rate_min =	8000,
			.rate_max =	8000,
			.channels_min =	1,
			.channels_max =	1,
		},
		.capture = {
			.stream_name =	"CS-VOICE Capture",
			.formats =	SNDRV_PCM_FMTBIT_S16_LE,
			.rates =	SNDRV_PCM_RATE_8000,
			.rate_min =	8000,
			.rate_max =	8000,
			.channels_min =	1,
			.channels_max =	1,
		},
		.ops = &q6voice_dai_ops,
	},
};

/* FIXME: Use codec2codec instead */
static struct snd_pcm_hardware q6voice_dai_hardware = {
	.info =			SNDRV_PCM_INFO_INTERLEAVED,
	.buffer_bytes_max =	4096 * 2,
	.period_bytes_min =	2048,
	.period_bytes_max =	4096,
	.periods_min =		2,
	.periods_max =		4,
	.fifo_size =		0,
};

static int q6voice_dai_open(struct snd_soc_component *component,
			    struct snd_pcm_substream *substream)
{
	substream->runtime->hw = q6voice_dai_hardware;
	return 0;
}

static int q6voice_get_mixer(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_dapm_context *dapm = snd_soc_dapm_kcontrol_to_dapm(kcontrol);
	struct snd_soc_component *c = snd_soc_dapm_to_component(dapm);
	struct soc_mixer_control *mc =
		(struct soc_mixer_control *)kcontrol->private_value;
	struct q6voice *v = snd_soc_component_get_drvdata(c);
	bool capture = !!mc->shift;

	ucontrol->value.integer.value[0] =
		q6voice_get_port(v, Q6VOICE_PATH_VOICE, capture) == mc->reg;
	return 0;
}

static int q6voice_put_mixer(struct snd_kcontrol *kcontrol, struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_dapm_context *dapm = snd_soc_dapm_kcontrol_to_dapm(kcontrol);
	struct snd_soc_component *c = snd_soc_dapm_to_component(dapm);
	struct soc_mixer_control *mc =
		(struct soc_mixer_control *)kcontrol->private_value;
	struct q6voice *v = snd_soc_component_get_drvdata(c);
	bool val = !!ucontrol->value.integer.value[0];
	bool capture = !!mc->shift;

	if (val)
		q6voice_set_port(v, Q6VOICE_PATH_VOICE, capture, mc->reg);
	else if (q6voice_get_port(v, Q6VOICE_PATH_VOICE, capture) == mc->reg)
		q6voice_set_port(v, Q6VOICE_PATH_VOICE, capture, 0);

	snd_soc_dapm_mixer_update_power(dapm, kcontrol, val, NULL);
	return 1;
}

static const struct snd_kcontrol_new voice_tx_mixer_controls[] = {
	SOC_SINGLE_EXT("PRI_MI2S_TX", PRIMARY_MI2S_TX, 1, 1, 0,
		       q6voice_get_mixer, q6voice_put_mixer),
	SOC_SINGLE_EXT("SEC_MI2S_TX", SECONDARY_MI2S_TX, 1, 1, 0,
		       q6voice_get_mixer, q6voice_put_mixer),
	SOC_SINGLE_EXT("TERT_MI2S_TX", TERTIARY_MI2S_TX, 1, 1, 0,
		       q6voice_get_mixer, q6voice_put_mixer),
	SOC_SINGLE_EXT("QUAT_MI2S_TX", QUATERNARY_MI2S_TX, 1, 1, 0,
		       q6voice_get_mixer, q6voice_put_mixer),
	SOC_SINGLE_EXT("QUIN_MI2S_TX", QUINARY_MI2S_TX, 1, 1, 0,
		       q6voice_get_mixer, q6voice_put_mixer),
	SOC_SINGLE_EXT("TX_CODEC_DMA_TX_3", TX_CODEC_DMA_TX_3, 1, 1, 0,
		       q6voice_get_mixer, q6voice_put_mixer),
	SOC_SINGLE_EXT("VA_CODEC_DMA_TX_0", VA_CODEC_DMA_TX_0, 1, 1, 0,
		       q6voice_get_mixer, q6voice_put_mixer),
};

static const struct snd_kcontrol_new primary_mi2s_rx_mixer_controls[] = {
	SOC_SINGLE_EXT("CS-Voice", PRIMARY_MI2S_RX, 0, 1, 0,
		       q6voice_get_mixer, q6voice_put_mixer)
};

static const struct snd_kcontrol_new secondary_mi2s_rx_mixer_controls[] = {
	SOC_SINGLE_EXT("CS-Voice", SECONDARY_MI2S_RX, 0, 1, 0,
		       q6voice_get_mixer, q6voice_put_mixer)
};

static const struct snd_kcontrol_new tertiary_mi2s_rx_mixer_controls[] = {
	SOC_SINGLE_EXT("CS-Voice", TERTIARY_MI2S_RX, 0, 1, 0,
		       q6voice_get_mixer, q6voice_put_mixer)
};

static const struct snd_kcontrol_new quaternary_mi2s_rx_mixer_controls[] = {
	SOC_SINGLE_EXT("CS-Voice", QUATERNARY_MI2S_RX, 0, 1, 0,
		       q6voice_get_mixer, q6voice_put_mixer)
};

static const struct snd_kcontrol_new quinary_mi2s_rx_mixer_controls[] = {
	SOC_SINGLE_EXT("CS-Voice", QUINARY_MI2S_RX, 0, 1, 0,
		       q6voice_get_mixer, q6voice_put_mixer)
};

static const struct snd_soc_dapm_widget q6voice_dapm_widgets[] = {
	SND_SOC_DAPM_AIF_IN("CS-VOICE_DL1", "CS-VOICE Playback", 0, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_AIF_OUT("CS-VOICE_UL1", "CS-VOICE Capture", 0, SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_MIXER("CS-Voice Capture Mixer", SND_SOC_NOPM, 0, 0,
			   voice_tx_mixer_controls,
			   ARRAY_SIZE(voice_tx_mixer_controls)),
	SND_SOC_DAPM_MIXER("PRI_MI2S_RX Voice Mixer", SND_SOC_NOPM, 0, 0,
			   primary_mi2s_rx_mixer_controls,
			   ARRAY_SIZE(primary_mi2s_rx_mixer_controls)),
	SND_SOC_DAPM_MIXER("SEC_MI2S_RX Voice Mixer", SND_SOC_NOPM, 0, 0,
			   secondary_mi2s_rx_mixer_controls,
			   ARRAY_SIZE(secondary_mi2s_rx_mixer_controls)),
	SND_SOC_DAPM_MIXER("TERT_MI2S_RX Voice Mixer", SND_SOC_NOPM, 0, 0,
			   tertiary_mi2s_rx_mixer_controls,
			   ARRAY_SIZE(tertiary_mi2s_rx_mixer_controls)),
	SND_SOC_DAPM_MIXER("QUAT_MI2S_RX Voice Mixer", SND_SOC_NOPM, 0, 0,
			   quaternary_mi2s_rx_mixer_controls,
			   ARRAY_SIZE(quaternary_mi2s_rx_mixer_controls)),
	SND_SOC_DAPM_MIXER("QUIN_MI2S_RX Voice Mixer", SND_SOC_NOPM, 0, 0,
			   quinary_mi2s_rx_mixer_controls,
			   ARRAY_SIZE(quinary_mi2s_rx_mixer_controls)),
};

static const struct snd_soc_dapm_route q6voice_dapm_routes[] = {
	{ "CS-Voice Capture Mixer",	"PRI_MI2S_TX",	"PRI_MI2S_TX" },
	{ "CS-Voice Capture Mixer",	"SEC_MI2S_TX",	"SEC_MI2S_TX" },
	{ "CS-Voice Capture Mixer",	"TERT_MI2S_TX",	"TERT_MI2S_TX" },
	{ "CS-Voice Capture Mixer",	"QUAT_MI2S_TX",	"QUAT_MI2S_TX" },
	{ "CS-Voice Capture Mixer",	"QUIN_MI2S_TX",	"QUIN_MI2S_TX" },
	{ "CS-Voice Capture Mixer",	"TX_CODEC_DMA_TX_3",	"TX_CODEC_DMA_TX_3" },
	{ "CS-Voice Capture Mixer",	"VA_CODEC_DMA_TX_0",	"VA_CODEC_DMA_TX_0" },
	{ "CS-VOICE_UL1",		NULL,		"CS-Voice Capture Mixer" },

	{ "PRI_MI2S_RX Voice Mixer",	"CS-Voice",	"CS-VOICE_DL1" },
	{ "SEC_MI2S_RX Voice Mixer",	"CS-Voice",	"CS-VOICE_DL1" },
	{ "TERT_MI2S_RX Voice Mixer",	"CS-Voice",	"CS-VOICE_DL1" },
	{ "QUAT_MI2S_RX Voice Mixer",	"CS-Voice",	"CS-VOICE_DL1" },
	{ "QUIN_MI2S_RX Voice Mixer",	"CS-Voice",	"CS-VOICE_DL1" },
	{ "PRI_MI2S_RX",		NULL,		"PRI_MI2S_RX Voice Mixer" },
	{ "SEC_MI2S_RX",		NULL,		"SEC_MI2S_RX Voice Mixer" },
	{ "TERT_MI2S_RX",		NULL,		"TERT_MI2S_RX Voice Mixer" },
	{ "QUAT_MI2S_RX",		NULL,		"QUAT_MI2S_RX Voice Mixer" },
	{ "QUIN_MI2S_RX",		NULL,		"QUIN_MI2S_RX Voice Mixer" },
};

static unsigned int q6voice_reg_read(struct snd_soc_component *component,
				     unsigned int reg)
{
	/* default value */
	return 0;
}

static int q6voice_reg_write(struct snd_soc_component *component,
			     unsigned int reg, unsigned int val)
{
	/* dummy */
	return 0;
}

static const struct snd_soc_component_driver q6voice_dai_component = {
	.name = DRV_NAME,
	.open = q6voice_dai_open,

	.dapm_widgets = q6voice_dapm_widgets,
	.num_dapm_widgets = ARRAY_SIZE(q6voice_dapm_widgets),
	.dapm_routes = q6voice_dapm_routes,
	.num_dapm_routes = ARRAY_SIZE(q6voice_dapm_routes),
	.read = q6voice_reg_read,
	.write = q6voice_reg_write,

	/* Needs to probe after q6afe */
	.probe_order = SND_SOC_COMP_ORDER_LATE,
};

static int q6voice_dai_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct q6voice *v;
	int ret;

	ret = q6voice_mailbox_init(dev);
	if (ret)
		return ret;

	v = q6voice_create(dev);
	if (IS_ERR(v))
		return PTR_ERR(v);

	dev_set_drvdata(dev, v);

	return devm_snd_soc_register_component(dev, &q6voice_dai_component,
					       q6voice_dais,
					       ARRAY_SIZE(q6voice_dais));
}

static const struct of_device_id q6voice_dai_device_id[] = {
	{ .compatible = "qcom,q6voice-dais" },
	{},
};
MODULE_DEVICE_TABLE(of, q6voice_dai_device_id);

static struct platform_driver q6voice_dai_platform_driver = {
	.driver = {
		.name = "q6voice-dai",
		.of_match_table = of_match_ptr(q6voice_dai_device_id),
	},
	.probe = q6voice_dai_probe,
};

static int __init q6voice_dai_init(void)
{
	int ret;

	ret = platform_driver_register(&q6voice_dai_platform_driver);
	if (ret)
		return ret;

	if (IS_ENABLED(CONFIG_MHI_BUS)) {
		ret = mhi_driver_register(&q6voice_mhi_driver);
		if (ret)
			platform_driver_unregister(&q6voice_dai_platform_driver);
	}

	return ret;
}
module_init(q6voice_dai_init);

static void __exit q6voice_dai_exit(void)
{
	if (IS_ENABLED(CONFIG_MHI_BUS))
		mhi_driver_unregister(&q6voice_mhi_driver);
	platform_driver_unregister(&q6voice_dai_platform_driver);
}
module_exit(q6voice_dai_exit);

MODULE_AUTHOR("Stephan Gerhold <stephan@gerhold.net>");
MODULE_DESCRIPTION("Q6Voice DAI driver");
MODULE_LICENSE("GPL v2");
