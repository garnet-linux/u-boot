// SPDX-License-Identifier: GPL-2.0+
/*
 * Clock driver for Qualcomm SM7435: UFS and USB (high speed) only.
 * USB register offsets are the ones mainline Linux uses in gcc-sm4450.c.
 * UFS rates are left as programmed by ABL.
 */
#include <clk-uclass.h>
#include <dm.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <asm/io.h>
#include <dt-bindings/clock/qcom,gcc-sm7435.h>

#include "clock-qcom.h"

static const struct gate_clk sm7435_clks[] = {
	GATE_CLK(GCC_AGGRE_UFS_PHY_AXI_CLK, 0x870d4, BIT(0)),
	GATE_CLK(GCC_EUSB3_0_CLKREF_EN, 0x9c00c, BIT(0)),
	GATE_CLK(GCC_UFS_0_CLKREF_EN, 0x9c000, BIT(0)),
	GATE_CLK(GCC_UFS_PHY_AHB_CLK, 0x87020, BIT(0)),
	GATE_CLK(GCC_UFS_PHY_AXI_CLK, 0x87018, BIT(0)),
	GATE_CLK(GCC_UFS_PHY_ICE_CORE_CLK, 0x8706c, BIT(0)),
	GATE_CLK(GCC_UFS_PHY_PHY_AUX_CLK, 0x870a4, BIT(0)),
	GATE_CLK(GCC_UFS_PHY_RX_SYMBOL_0_CLK, 0x87028, BIT(0)),
	GATE_CLK(GCC_UFS_PHY_RX_SYMBOL_1_CLK, 0x870c0, BIT(0)),
	GATE_CLK(GCC_UFS_PHY_TX_SYMBOL_0_CLK, 0x87024, BIT(0)),
	GATE_CLK(GCC_UFS_PHY_UNIPRO_CORE_CLK, 0x87064, BIT(0)),
	GATE_CLK(GCC_USB30_PRIM_MASTER_CLK, 0x49018, BIT(0)),
	GATE_CLK(GCC_USB30_PRIM_MOCK_UTMI_CLK, 0x49024, BIT(0)),
	GATE_CLK(GCC_USB30_PRIM_SLEEP_CLK, 0x49020, BIT(0)),
	GATE_CLK(GCC_CFG_NOC_USB3_PRIM_AXI_CLK, 0x49084, BIT(0)),
	GATE_CLK(GCC_AGGRE_USB3_PRIM_AXI_CLK, 0x49088, BIT(0)),
};

static ulong sm7435_set_rate(struct clk *clk, ulong rate)
{
	return rate;
}

/* Power up USB as mainline does. Nothing is switched off again for Linux. */
static void sm7435_usb_power_on(phys_addr_t base)
{
	int i;

	clrbits_le32(base + 0x49004, BIT(0));
	for (i = 0; i < 1000 && !(readl(base + 0x49004) & BIT(31)); i++)
		udelay(10);

	setbits_le32(base + 0x49000, BIT(0));
	udelay(100);
	clrbits_le32(base + 0x49000, BIT(0));
	udelay(100);
}

static int sm7435_enable(struct clk *clk)
{
	struct msm_clk_priv *priv = dev_get_priv(clk->dev);

	int ret;

	/* ABL only sets these up when it used USB itself (fastboot) */
	if (clk->id == GCC_CFG_NOC_USB3_PRIM_AXI_CLK)
		sm7435_usb_power_on(priv->base);

	if (clk->id == GCC_USB30_PRIM_MASTER_CLK) {
		/* 133.33 MHz from GPLL0 */
		clk_rcg_set_rate_mnd(priv->base, 0x49028, (int)(2 * 4.5 - 1),
				     0, 0, CFG_CLK_SRC_GPLL0, 8);
		/* mock UTMI from XO */
		clk_rcg_set_rate(priv->base, 0x49040, 0, 0);
	}

	ret = qcom_gate_clk_en(priv, clk->id);
	udelay(10);

	return ret;
}

static const struct qcom_reset_map sm7435_gcc_resets[] = {
	[GCC_QUSB2PHY_PRIM_BCR] = { 0x22000 },
	[GCC_UFS_PHY_BCR] = { 0x87000 },
};

static const struct qcom_power_map sm7435_gdscs[] = {
	[UFS_PHY_GDSC] = { .reg = 0x87004, .flags = POLL_CFG_GDSCR | RETAIN_FF_ENABLE },
};

static struct msm_clk_data sm7435_gcc_data = {
	.resets = sm7435_gcc_resets,
	.num_resets = ARRAY_SIZE(sm7435_gcc_resets),
	.clks = sm7435_clks,
	.num_clks = ARRAY_SIZE(sm7435_clks),
	.power_domains = sm7435_gdscs,
	.num_power_domains = ARRAY_SIZE(sm7435_gdscs),
	.enable = sm7435_enable,
	.set_rate = sm7435_set_rate,
};

static const struct udevice_id gcc_sm7435_of_match[] = {
	{ .compatible = "qcom,gcc-sm7435", .data = (ulong)&sm7435_gcc_data },
	{ }
};

U_BOOT_DRIVER(gcc_sm7435) = {
	.name		= "gcc_sm7435",
	.id		= UCLASS_NOP,
	.of_match	= gcc_sm7435_of_match,
	.bind		= qcom_cc_bind,
	.flags		= DM_FLAG_PRE_RELOC | DM_FLAG_DEFAULT_PD_CTRL_OFF,
};
