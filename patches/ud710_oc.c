// SPDX-License-Identifier: GPL-2.0
/*
 * Runtime CPU / GPU / SCU / Thermal tuning interface for UNISOC UD710 (CB-X2)
 * Exposes /sys/kernel/ud710_oc/ for live voltage, MPLL/GPLL frequency, and OTP control.
 */
#define pr_fmt(fmt) "ud710_oc: " fmt

#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/kobject.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/sysfs.h>

#define TOP_DVFS_BASE		0x322a0000UL
#define APCPU_DVFS_BASE		0x322a8000UL
#define MPLL0_BASE		0x32418000UL
#define MPLL1_BASE		0x323c0000UL
#define MPLL2_BASE		0x32410000UL
#define GPU_DVFS_BASE		0x60110000UL
#define AON_APB_BASE		0x32090000UL

#define MPLL0_IDX_OFF		0x0020
#define MPLL1_IDX_OFF		0x0020
#define MPLL2_IDX_OFF		0x001c

#define TOP_DCDC_MM_VOLT1	0x0230
#define TOP_DCDC_MM_VOLT0	0x0234
#define TOP_DCDC_MM_DBG		0x0020
#define TOP_CPU0_I2C_VOL0	0x0260
#define TOP_CPU1_I2C_VOL0	0x0280

#define APCPU_LIT_WORK_CFG	0x0214
#define APCPU_BIG_WORK_CFG	0x0224
#define APCPU_SCU_WORK_CFG	0x022c

#define GPU_VOLT_DBG		0x002c
#define GPU_CGM_DBG		0x0034
#define GPU_CORE_IDX0_MAP	0x0048
#define GPU_DVFS_IDX_CFG	0x008c

#define AON_OVERHEAT_CTRL	0x022c

extern int sprd_thermal_set_otp_temp(int temp_mc);
extern int sprd_thermal_get_otp_temp(void);

static DEFINE_MUTEX(oc_lock);
static void __iomem *top_dvfs;
static void __iomem *apcpu_dvfs;
static void __iomem *mpll0_base;
static void __iomem *mpll1_base;
static void __iomem *mpll2_base;
static void __iomem *gpu_dvfs;
static void __iomem *aon_apb;
static struct kobject *oc_kobj;

static const u32 gpu_mem_idx_off[8] = {
	0x0068, 0x006c, 0x0070, 0x0074,
	0x007c, 0x0080, 0x0084, 0x0088
};

static u32 calc_icp_for_mhz(u32 mhz)
{
	if (mhz <= 1200)
		return 0;
	if (mhz <= 1400)
		return 1;
	if (mhz <= 1600)
		return 2;
	if (mhz <= 1800)
		return 3;
	if (mhz <= 2000)
		return 4;
	if (mhz <= 2250)
		return 5;
	return 6;
}

static u32 mpll_reg_to_mhz(u32 val)
{
	u32 n = (val >> 4) & 0x7ff;
	u32 postdiv = (val >> 3) & 0x1;
	u32 mhz = n * 26U;

	if (postdiv)
		mhz /= 2U;
	return mhz;
}

static u32 mhz_to_mpll_reg(u32 mhz)
{
	u32 postdiv = 0;
	u32 vco_mhz = mhz;
	u32 n, icp;

	if (vco_mhz < 1000) {
		postdiv = 1;
		vco_mhz *= 2U;
	}
	n = (vco_mhz + 13U) / 26U;
	if (n < 20)
		n = 20;
	if (n > 150)
		n = 150;
	icp = calc_icp_for_mhz(vco_mhz);
	return ((n & 0x7ff) << 4) | ((postdiv & 0x1) << 3) | (icp & 0x7);
}

static int parse_u32_list(const char *buf, u32 *out, int expected)
{
	char *kbuf, *p, *tok;
	int n = 0;
	unsigned int v;

	kbuf = kstrdup(buf, GFP_KERNEL);
	if (!kbuf)
		return -ENOMEM;

	p = kbuf;
	while ((tok = strsep(&p, " \t\n\r,")) != NULL) {
		if (!*tok)
			continue;
		if (n >= expected) {
			kfree(kbuf);
			return -EINVAL;
		}
		if (kstrtouint(tok, 0, &v)) {
			kfree(kbuf);
			return -EINVAL;
		}
		out[n++] = v;
	}
	kfree(kbuf);
	return (n == expected) ? 0 : -EINVAL;
}

static ssize_t cpu0_mpll_mhz_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	int i, len = 0;

	mutex_lock(&oc_lock);
	for (i = 0; i < 8; i++) {
		u32 v = readl(mpll0_base + MPLL0_IDX_OFF + i * 4);

		len += scnprintf(buf + len, PAGE_SIZE - len, "%u%s",
				 mpll_reg_to_mhz(v), (i == 7) ? "\n" : " ");
	}
	mutex_unlock(&oc_lock);
	return len;
}

static ssize_t cpu0_mpll_mhz_store(struct kobject *kobj,
				   struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	u32 vals[8];
	int i, ret = parse_u32_list(buf, vals, 8);

	if (ret)
		return ret;
	for (i = 0; i < 8; i++) {
		if (vals[i] < 500 || vals[i] > 2600)
			return -EINVAL;
	}
	mutex_lock(&oc_lock);
	for (i = 0; i < 8; i++)
		writel(mhz_to_mpll_reg(vals[i]), mpll0_base + MPLL0_IDX_OFF + i * 4);
	mutex_unlock(&oc_lock);
	return count;
}

static ssize_t cpu1_mpll_mhz_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	int i, len = 0;

	mutex_lock(&oc_lock);
	for (i = 0; i < 8; i++) {
		u32 v = readl(mpll1_base + MPLL1_IDX_OFF + i * 4);

		len += scnprintf(buf + len, PAGE_SIZE - len, "%u%s",
				 mpll_reg_to_mhz(v), (i == 7) ? "\n" : " ");
	}
	mutex_unlock(&oc_lock);
	return len;
}

static ssize_t cpu1_mpll_mhz_store(struct kobject *kobj,
				   struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	u32 vals[8];
	int i, ret = parse_u32_list(buf, vals, 8);

	if (ret)
		return ret;
	for (i = 0; i < 8; i++) {
		if (vals[i] < 500 || vals[i] > 2800)
			return -EINVAL;
	}
	mutex_lock(&oc_lock);
	for (i = 0; i < 8; i++)
		writel(mhz_to_mpll_reg(vals[i]), mpll1_base + MPLL1_IDX_OFF + i * 4);
	mutex_unlock(&oc_lock);
	return count;
}

static ssize_t scu_mpll_mhz_show(struct kobject *kobj,
				 struct kobj_attribute *attr, char *buf)
{
	int i, len = 0;

	mutex_lock(&oc_lock);
	for (i = 0; i < 8; i++) {
		u32 v = readl(mpll2_base + MPLL2_IDX_OFF + i * 4);

		len += scnprintf(buf + len, PAGE_SIZE - len, "%u%s",
				 mpll_reg_to_mhz(v), (i == 7) ? "\n" : " ");
	}
	mutex_unlock(&oc_lock);
	return len;
}

static ssize_t scu_mpll_mhz_store(struct kobject *kobj,
				  struct kobj_attribute *attr,
				  const char *buf, size_t count)
{
	u32 vals[8];
	int i, ret = parse_u32_list(buf, vals, 8);

	if (ret)
		return ret;
	for (i = 0; i < 8; i++) {
		if (vals[i] < 400 || vals[i] > 2000)
			return -EINVAL;
	}
	mutex_lock(&oc_lock);
	for (i = 0; i < 8; i++)
		writel(mhz_to_mpll_reg(vals[i]), mpll2_base + MPLL2_IDX_OFF + i * 4);
	mutex_unlock(&oc_lock);
	return count;
}

static ssize_t cpu0_grades_mv_show(struct kobject *kobj,
				   struct kobj_attribute *attr, char *buf)
{
	int i, len = 0;

	mutex_lock(&oc_lock);
	for (i = 0; i < 7; i++) {
		u32 reg = readl(top_dvfs + TOP_CPU0_I2C_VOL0 + (i / 2) * 4);
		u32 raw = (i & 1) ? ((reg >> 16) & 0xffff) : (reg & 0xffff);
		u32 mv = 300U + raw * 10U;

		len += scnprintf(buf + len, PAGE_SIZE - len, "%u%s",
				 mv, (i == 6) ? "\n" : " ");
	}
	mutex_unlock(&oc_lock);
	return len;
}

static ssize_t cpu0_grades_mv_store(struct kobject *kobj,
				    struct kobj_attribute *attr,
				    const char *buf, size_t count)
{
	u32 mv[7];
	int i, ret = parse_u32_list(buf, mv, 7);

	if (ret)
		return ret;
	for (i = 0; i < 7; i++) {
		if (mv[i] < 600 || mv[i] > 1350)
			return -EINVAL;
		if (i > 0 && mv[i] < mv[i - 1])
			return -EINVAL;
	}
	mutex_lock(&oc_lock);
	for (i = 0; i < 4; i++) {
		u32 lo = (mv[i * 2] - 300U) / 10U;
		u32 reg = readl(top_dvfs + TOP_CPU0_I2C_VOL0 + i * 4);

		if (i < 3) {
			u32 hi = (mv[i * 2 + 1] - 300U) / 10U;

			reg = (lo & 0xffff) | ((hi & 0xffff) << 16);
		} else {
			reg = (reg & 0xffff0000U) | (lo & 0xffff);
		}
		writel(reg, top_dvfs + TOP_CPU0_I2C_VOL0 + i * 4);
	}
	mutex_unlock(&oc_lock);
	return count;
}

static ssize_t cpu1_grades_mv_show(struct kobject *kobj,
				   struct kobj_attribute *attr, char *buf)
{
	int i, len = 0;

	mutex_lock(&oc_lock);
	for (i = 0; i < 7; i++) {
		u32 reg = readl(top_dvfs + TOP_CPU1_I2C_VOL0 + (i / 2) * 4);
		u32 raw = (i & 1) ? ((reg >> 16) & 0xffff) : (reg & 0xffff);
		u32 mv = raw * 10U;

		len += scnprintf(buf + len, PAGE_SIZE - len, "%u%s",
				 mv, (i == 6) ? "\n" : " ");
	}
	mutex_unlock(&oc_lock);
	return len;
}

static ssize_t cpu1_grades_mv_store(struct kobject *kobj,
				    struct kobj_attribute *attr,
				    const char *buf, size_t count)
{
	u32 mv[7];
	int i, ret = parse_u32_list(buf, mv, 7);

	if (ret)
		return ret;
	for (i = 0; i < 7; i++) {
		if (mv[i] < 600 || mv[i] > 1400)
			return -EINVAL;
		if (i > 0 && mv[i] < mv[i - 1])
			return -EINVAL;
	}
	mutex_lock(&oc_lock);
	for (i = 0; i < 4; i++) {
		u32 lo = mv[i * 2] / 10U;
		u32 reg = readl(top_dvfs + TOP_CPU1_I2C_VOL0 + i * 4);

		if (i < 3) {
			u32 hi = mv[i * 2 + 1] / 10U;

			reg = (lo & 0xffff) | ((hi & 0xffff) << 16);
		} else {
			reg = (reg & 0xffff0000U) | (lo & 0xffff);
		}
		writel(reg, top_dvfs + TOP_CPU1_I2C_VOL0 + i * 4);
	}
	mutex_unlock(&oc_lock);
	return count;
}

static ssize_t gpu_gpll_mhz_show(struct kobject *kobj,
				 struct kobj_attribute *attr, char *buf)
{
	struct clk *gpll = __clk_lookup("gpll");
	unsigned long rate = gpll ? clk_get_rate(gpll) : 0;

	return scnprintf(buf, PAGE_SIZE, "%lu\n", rate / 1000000UL);
}

static ssize_t gpu_gpll_mhz_store(struct kobject *kobj,
				  struct kobj_attribute *attr,
				  const char *buf, size_t count)
{
	struct clk *gpll = __clk_lookup("gpll");
	unsigned int mhz;
	int ret;

	if (!gpll)
		return -ENODEV;
	if (kstrtouint(buf, 0, &mhz))
		return -EINVAL;
	if (mhz < 384 || mhz > 1300)
		return -EINVAL;

	mutex_lock(&oc_lock);
	ret = clk_set_rate(gpll, (unsigned long)mhz * 1000000UL);
	mutex_unlock(&oc_lock);
	return ret ? ret : count;
}

static ssize_t gpu_grades_mv_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	u32 v0, v1, g[4];

	mutex_lock(&oc_lock);
	v0 = readl(top_dvfs + TOP_DCDC_MM_VOLT0);
	v1 = readl(top_dvfs + TOP_DCDC_MM_VOLT1);
	mutex_unlock(&oc_lock);

	g[0] = ((v0 & 0x1ff) * 3125U) / 1000U;
	g[1] = (((v0 >> 9) & 0x1ff) * 3125U) / 1000U;
	g[2] = (((v0 >> 18) & 0x1ff) * 3125U) / 1000U;
	g[3] = ((v1 & 0x1ff) * 3125U) / 1000U;

	return scnprintf(buf, PAGE_SIZE, "%u %u %u %u\n", g[0], g[1], g[2], g[3]);
}

static ssize_t gpu_grades_mv_store(struct kobject *kobj,
				   struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	u32 mv[4], raw[4], v0, v1;
	int i, ret = parse_u32_list(buf, mv, 4);

	if (ret)
		return ret;
	for (i = 0; i < 4; i++) {
		if (mv[i] < 550 || mv[i] > 1100)
			return -EINVAL;
		raw[i] = ((mv[i] * 1000U) + 1562U) / 3125U;
		if (raw[i] > 0x1ff)
			raw[i] = 0x1ff;
	}
	mutex_lock(&oc_lock);
	v0 = readl(top_dvfs + TOP_DCDC_MM_VOLT0);
	v1 = readl(top_dvfs + TOP_DCDC_MM_VOLT1);
	v0 = (v0 & ~0x07ffffffU) | (raw[0] & 0x1ff) |
	     ((raw[1] & 0x1ff) << 9) | ((raw[2] & 0x1ff) << 18);
	v1 = (v1 & ~0x1ffU) | (raw[3] & 0x1ff);
	writel(v0, top_dvfs + TOP_DCDC_MM_VOLT0);
	writel(v1, top_dvfs + TOP_DCDC_MM_VOLT1);
	mutex_unlock(&oc_lock);
	return count;
}

static ssize_t gpu_core_vol_idx_show(struct kobject *kobj,
				     struct kobj_attribute *attr, char *buf)
{
	int i, len = 0;

	mutex_lock(&oc_lock);
	for (i = 0; i < 8; i++) {
		u32 v = readl(gpu_dvfs + GPU_CORE_IDX0_MAP + i * 4);

		len += scnprintf(buf + len, PAGE_SIZE - len, "%u%s",
				 (v >> 14) & 0x7, (i == 7) ? "\n" : " ");
	}
	mutex_unlock(&oc_lock);
	return len;
}

static ssize_t gpu_core_vol_idx_store(struct kobject *kobj,
				      struct kobj_attribute *attr,
				      const char *buf, size_t count)
{
	u32 idx[8];
	int i, ret = parse_u32_list(buf, idx, 8);

	if (ret)
		return ret;
	for (i = 0; i < 8; i++) {
		if (idx[i] > 3)
			return -EINVAL;
	}
	mutex_lock(&oc_lock);
	for (i = 0; i < 8; i++) {
		u32 c = readl(gpu_dvfs + GPU_CORE_IDX0_MAP + i * 4);
		u32 m = readl(gpu_dvfs + gpu_mem_idx_off[i]);

		c = (c & ~(0x7U << 14)) | (idx[i] << 14);
		m = (m & ~(0x7U << 17)) | (idx[i] << 17);
		writel(c, gpu_dvfs + GPU_CORE_IDX0_MAP + i * 4);
		writel(m, gpu_dvfs + gpu_mem_idx_off[i]);
	}
	mutex_unlock(&oc_lock);
	return count;
}

static ssize_t thermal_otp_c_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
	u32 ctrl = readl(aon_apb + AON_OVERHEAT_CTRL);
	int otp_c = sprd_thermal_get_otp_temp() / 1000;

	return scnprintf(buf, PAGE_SIZE, "%d (aon_overheat_ctrl=0x%x)\n",
			 otp_c, ctrl & 0xff);
}

static ssize_t thermal_otp_c_store(struct kobject *kobj,
				   struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	int deg;
	u32 ctrl;

	if (kstrtoint(buf, 0, &deg))
		return -EINVAL;
	if (deg != 0 && (deg < 75 || deg > 160))
		return -EINVAL;

	mutex_lock(&oc_lock);
	ctrl = readl(aon_apb + AON_OVERHEAT_CTRL);
	if (deg == 0) {
		writel(ctrl & ~0xffU, aon_apb + AON_OVERHEAT_CTRL);
	} else {
		writel((ctrl & ~0xfU) | 0xf0U, aon_apb + AON_OVERHEAT_CTRL);
		sprd_thermal_set_otp_temp(deg * 1000);
	}
	mutex_unlock(&oc_lock);
	return count;
}

static ssize_t status_show(struct kobject *kobj,
			   struct kobj_attribute *attr, char *buf)
{
	struct clk *gpll = __clk_lookup("gpll");
	unsigned long gpll_mhz = gpll ? (clk_get_rate(gpll) / 1000000UL) : 0;
	u32 lit_idx, big_idx, scu_idx, gpu_idx, gpu_cgm, gpu_vdbg, mm_v0, mm_v1;
	u32 mm_g[4], gpu_core_sel, gpu_core_div, gpu_cur_mhz = 0;
	u32 gpu_v_idx;
	static const u32 gpu_parent_mhz[6] = {26, 384, 512, 614, 768, 0};

	mutex_lock(&oc_lock);
	lit_idx = readl(apcpu_dvfs + APCPU_LIT_WORK_CFG) & 0xf;
	big_idx = readl(apcpu_dvfs + APCPU_BIG_WORK_CFG) & 0xf;
	scu_idx = readl(apcpu_dvfs + APCPU_SCU_WORK_CFG) & 0xf;
	gpu_idx = readl(gpu_dvfs + GPU_DVFS_IDX_CFG) & 0x7;
	gpu_cgm = readl(gpu_dvfs + GPU_CGM_DBG);
	gpu_vdbg = readl(gpu_dvfs + GPU_VOLT_DBG);
	mm_v0 = readl(top_dvfs + TOP_DCDC_MM_VOLT0);
	mm_v1 = readl(top_dvfs + TOP_DCDC_MM_VOLT1);
	mutex_unlock(&oc_lock);

	mm_g[0] = ((mm_v0 & 0x1ff) * 3125U) / 1000U;
	mm_g[1] = (((mm_v0 >> 9) & 0x1ff) * 3125U) / 1000U;
	mm_g[2] = (((mm_v0 >> 18) & 0x1ff) * 3125U) / 1000U;
	mm_g[3] = ((mm_v1 & 0x1ff) * 3125U) / 1000U;

	gpu_core_sel = (gpu_cgm >> 12) & 0x7;
	gpu_core_div = ((gpu_cgm >> 9) & 0x7) + 1;
	if (gpu_core_sel < 5)
		gpu_cur_mhz = gpu_parent_mhz[gpu_core_sel] / gpu_core_div;
	else if (gpu_core_sel == 5)
		gpu_cur_mhz = (u32)(gpll_mhz / gpu_core_div);

	gpu_v_idx = (gpu_vdbg >> 12) & 0x7;
	return scnprintf(buf, PAGE_SIZE,
		"lit_idx=%u big_idx=%u scu_idx=%u gpu_idx=%u\n"
		"gpu_hw_mhz=%u gpu_core_sel=%u gpu_core_div=%u gpll_mhz=%lu\n"
		"gpu_volt_grade=%u gpu_volt_mv=%u\n"
		"otp_c=%d\n",
		lit_idx, big_idx, scu_idx, gpu_idx,
		gpu_cur_mhz, gpu_core_sel, gpu_core_div, gpll_mhz,
		gpu_v_idx, (gpu_v_idx < 4) ? mm_g[gpu_v_idx] : 0,
		sprd_thermal_get_otp_temp() / 1000);
}

static struct kobj_attribute attr_cpu0_mpll = __ATTR_RW(cpu0_mpll_mhz);
static struct kobj_attribute attr_cpu1_mpll = __ATTR_RW(cpu1_mpll_mhz);
static struct kobj_attribute attr_scu_mpll  = __ATTR_RW(scu_mpll_mhz);
static struct kobj_attribute attr_cpu0_mv   = __ATTR_RW(cpu0_grades_mv);
static struct kobj_attribute attr_cpu1_mv   = __ATTR_RW(cpu1_grades_mv);
static struct kobj_attribute attr_gpu_gpll  = __ATTR_RW(gpu_gpll_mhz);
static struct kobj_attribute attr_gpu_mv    = __ATTR_RW(gpu_grades_mv);
static struct kobj_attribute attr_gpu_vidx  = __ATTR_RW(gpu_core_vol_idx);
static struct kobj_attribute attr_otp_c     = __ATTR_RW(thermal_otp_c);
static struct kobj_attribute attr_status    = __ATTR_RO(status);

static struct attribute *ud710_oc_attrs[] = {
	&attr_cpu0_mpll.attr,
	&attr_cpu1_mpll.attr,
	&attr_scu_mpll.attr,
	&attr_cpu0_mv.attr,
	&attr_cpu1_mv.attr,
	&attr_gpu_gpll.attr,
	&attr_gpu_mv.attr,
	&attr_gpu_vidx.attr,
	&attr_otp_c.attr,
	&attr_status.attr,
	NULL,
};

static const struct attribute_group ud710_oc_group = {
	.attrs = ud710_oc_attrs,
};

static int __init ud710_oc_init(void)
{
	struct clk *gpll;
	int ret;

	top_dvfs   = ioremap(TOP_DVFS_BASE, 0x1000);
	apcpu_dvfs = ioremap(APCPU_DVFS_BASE, 0x1000);
	mpll0_base = ioremap(MPLL0_BASE, 0x1000);
	mpll1_base = ioremap(MPLL1_BASE, 0x1000);
	mpll2_base = ioremap(MPLL2_BASE, 0x1000);
	gpu_dvfs   = ioremap(GPU_DVFS_BASE, 0x1000);
	aon_apb    = ioremap(AON_APB_BASE, 0x1000);

	if (!top_dvfs || !apcpu_dvfs || !mpll0_base || !mpll1_base ||
	    !mpll2_base || !gpu_dvfs || !aon_apb) {
		pr_err("ioremap failed\n");
		return -ENOMEM;
	}

	/*
	 * Raising the ceiling needs no extra OPP rows: the existing top gear simply
	 * points at an MPLL hardware index whose divider we reprogram, so the gear
	 * runs faster while keeping its original voltage gear (no over-voltage).
	 *
	 * Index used by the TOP gear, decoded from the factory DTB dvfs tables
	 * (work/dtb_out/cur_0.dts):
	 *   lit-core-dvfs-tbl (7 cols sel div gear scu periph gic mpll) -> mpll max 5
	 *       614.4 768 962 1144 1228.8 1482 1534 1716 1820 MHz  <->  idx 0..5
	 *   big-core-dvfs-tbl (8 cols ... mpll gic)                   -> mpll max 3
	 *       1228.8 1482 1534 1742 1794 1820 MHz                <->  idx 0..3
	 *
	 * Default is the conservative "public preset" step:
	 *   A55 top 1820 -> 1976 MHz  (MPLL0 idx5)
	 *   A75 top 1820 -> 2028 MHz  (MPLL1 idx3)
	 * The remaining slots are unused by the tables and are pre-filled so the
	 * user can switch to 2106 / 2184 / 2314 MHz at runtime.
	 */
	writel(mhz_to_mpll_reg(1976), mpll0_base + MPLL0_IDX_OFF + 5 * 4);
	writel(mhz_to_mpll_reg(2106), mpll0_base + MPLL0_IDX_OFF + 6 * 4);
	writel(mhz_to_mpll_reg(2106), mpll0_base + MPLL0_IDX_OFF + 7 * 4);

	writel(mhz_to_mpll_reg(2028), mpll1_base + MPLL1_IDX_OFF + 3 * 4);
	writel(mhz_to_mpll_reg(2106), mpll1_base + MPLL1_IDX_OFF + 4 * 4);
	writel(mhz_to_mpll_reg(2184), mpll1_base + MPLL1_IDX_OFF + 5 * 4);
	writel(mhz_to_mpll_reg(2314), mpll1_base + MPLL1_IDX_OFF + 6 * 4);
	writel(mhz_to_mpll_reg(2314), mpll1_base + MPLL1_IDX_OFF + 7 * 4);

	/* Raise GPLL from 800 MHz -> 960 MHz for GPU top OPP (idx 10) */
	gpll = __clk_lookup("gpll");
	if (gpll) {
		ret = clk_set_rate(gpll, 960000000UL);
		pr_info("gpll set 960MHz ret=%d rate=%lu\n",
			ret, clk_get_rate(gpll));
	} else {
		pr_warn("gpll clk not found\n");
	}

	/* Populate DCDC_MM grade 3 with 850 mV (available if user switches gpu_core_vol_idx) */
	{
		u32 v1 = readl(top_dvfs + TOP_DCDC_MM_VOLT1);
		u32 raw850 = (850000U + 1562U) / 3125U; /* 272 = 0x110 */

		writel((v1 & ~0x1ffU) | raw850, top_dvfs + TOP_DCDC_MM_VOLT1);
	}

	oc_kobj = kobject_create_and_add("ud710_oc", kernel_kobj);
	if (!oc_kobj)
		return -ENOMEM;

	ret = sysfs_create_group(oc_kobj, &ud710_oc_group);
	if (ret) {
		kobject_put(oc_kobj);
		return ret;
	}

	pr_info("initialized (/sys/kernel/ud710_oc): A55 idx5=1976MHz A75 idx3=2028MHz GPU_GPLL=960MHz\n");
	return 0;
}
late_initcall(ud710_oc_init);
