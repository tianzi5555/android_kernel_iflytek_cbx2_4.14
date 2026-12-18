#!/usr/bin/env python3
import os
import re
import sys

root = sys.argv[1]

def patch_file(rel, fn):
    p = os.path.join(root, rel)
    with open(p, "r", encoding="utf-8") as f:
        txt = f.read()
    new_txt = fn(txt)
    if new_txt == txt:
        raise SystemExit(f"Patch made no changes to {rel}")
    with open(p, "w", encoding="utf-8", newline="\n") as f:
        f.write(new_txt)
    print(f"Patched {rel}")

# 1. drivers/soc/sprd/Kconfig
def patch_soc_kconfig(txt):
    add = """
config UD710_OC
\tbool "UD710 runtime OC/UV/thermal tuning sysfs"
\tdepends on ARCH_SPRD
\tdefault y
\thelp
\t  Exposes /sys/kernel/ud710_oc/ for runtime CPU/GPU/Thermal tuning.

config UD710_ALLOW_VENDOR_KO
\tbool "Allow loading prebuilt vendor kernel modules on slight CRC/vermagic mismatch"
\tdepends on MODULES
\tdefault y
\thelp
\t  Allows /vendor/lib/modules/*.ko to load cleanly when CONFIG_MODVERSIONS=y.
"""
    return txt + add

patch_file("drivers/soc/sprd/Kconfig", patch_soc_kconfig)

# 2. drivers/soc/sprd/Makefile
patch_file("drivers/soc/sprd/Makefile",
           lambda t: t + "\nobj-$(CONFIG_UD710_OC)\t\t+= ud710_oc.o\n")

# 3. drivers/cpufreq/sprd-hwdvfs-normal.c: keep pdata=NULL for sprd,roc1-cpudvfs
# so raw DTB I2C PMIC voltage grades (10mV steps) are preserved instead of SC2730 3.125mV overwrite
def patch_hwdvfs(txt):
    old = """\t{\n\t\t.compatible = "sprd,roc1-cpudvfs",\n\t\t.data = &ud710_dvfs_private_data,\n\t},"""
    new = """\t{\n\t\t.compatible = "sprd,roc1-cpudvfs",\n\t},"""
    assert old in txt, "sprd,roc1-cpudvfs entry not found"
    return txt.replace(old, new, 1)

patch_file("drivers/cpufreq/sprd-hwdvfs-normal.c", patch_hwdvfs)

# 4. drivers/thermal/sprd_thermal.c: allow higher OTP ceiling + dynamic update API
def patch_thermal(txt):
    assert "#include <linux/slab.h>" in txt
    txt = txt.replace("#include <linux/slab.h>",
                      "#include <linux/slab.h>\n#include <linux/mutex.h>", 1)
    assert "#define SPRD_TEMP_HIGH\t\t\t120000" in txt
    txt = txt.replace("#define SPRD_TEMP_HIGH\t\t\t120000",
                      "#define SPRD_TEMP_HIGH\t\t\t165000", 1)
    assert "#define SPRD_OTPTEMP\t\t\t120000" in txt
    txt = txt.replace("#define SPRD_OTPTEMP\t\t\t120000",
                      "static int sprd_otp_temp_mc = 120000;\nstatic LIST_HEAD(sprd_thm_devs);\nstatic DEFINE_MUTEX(sprd_thm_lock);", 1)
    txt = txt.replace("sen->otp_rawdata = sprd_temp_to_rawdata_v1(SPRD_OTPTEMP, sen);",
                      "sen->otp_rawdata = sprd_temp_to_rawdata_v1(sprd_otp_temp_mc, sen);", 1)
    old_probe_end = """\tlist_for_each_entry_safe(pos, temp, &thm->senlist, node)
\t\tpos->ready = true;

\tplatform_set_drvdata(pdev, thm);
\treturn 0;"""
    new_probe_end = """\tlist_for_each_entry_safe(pos, temp, &thm->senlist, node)
\t\tpos->ready = true;

\tmutex_lock(&sprd_thm_lock);
\tlist_add_tail(&thm->dev_node, &sprd_thm_devs);
\tmutex_unlock(&sprd_thm_lock);

\tplatform_set_drvdata(pdev, thm);
\treturn 0;"""
    assert old_probe_end in txt, "probe end not found"
    txt = txt.replace(old_probe_end, new_probe_end, 1)

    old_struct = """\tconst struct sprd_thm_variant_data *var_data;
};"""
    new_struct = """\tconst struct sprd_thm_variant_data *var_data;
\tstruct list_head dev_node;
};"""
    assert old_struct in txt, "struct sprd_thermal_data not found"
    txt = txt.replace(old_struct, new_struct, 1)

    api = """
int sprd_thermal_get_otp_temp(void)
{
\treturn sprd_otp_temp_mc;
}
EXPORT_SYMBOL_GPL(sprd_thermal_get_otp_temp);

int sprd_thermal_set_otp_temp(int temp_mc)
{
\tstruct sprd_thermal_data *thm;
\tstruct sprd_thermal_sensor *sen;

\tif (temp_mc < 70000 || temp_mc > 165000)
\t\treturn -EINVAL;

\tmutex_lock(&sprd_thm_lock);
\tsprd_otp_temp_mc = temp_mc;
\tlist_for_each_entry(thm, &sprd_thm_devs, dev_node) {
\t\tlist_for_each_entry(sen, &thm->senlist, node) {
\t\t\tsen->otp_rawdata = sprd_temp_to_rawdata_v1(temp_mc, sen);
\t\t\tsprd_thm_update_bits(thm->regbase + sen->overheat_hot_thres,
\t\t\t\t\t     SPRD_OVERHEAT_HOT_THRES_MASK,
\t\t\t\t\t     ((sen->otp_rawdata << SPRD_THM_OTP_TRIP_SHIFT) |
\t\t\t\t\t      sen->hot_rawdata));
\t\t}
\t\tsprd_thm_update_bits(thm->regbase + SPRD_THM_CTL,
\t\t\t\t     SPRD_THM_SET_RDY, SPRD_THM_SET_RDY);
\t}
\tmutex_unlock(&sprd_thm_lock);
\treturn 0;
}
EXPORT_SYMBOL_GPL(sprd_thermal_set_otp_temp);

module_platform_driver(sprd_thermal_driver);"""
    assert "module_platform_driver(sprd_thermal_driver);" in txt
    txt = txt.replace("module_platform_driver(sprd_thermal_driver);", api, 1)
    return txt

patch_file("drivers/thermal/sprd_thermal.c", patch_thermal)

# 5. kernel/module.c: allow vendor .ko loading under CONFIG_UD710_ALLOW_VENDOR_KO
def patch_module_c(txt):
    old_bad = """bad_version:
\tpr_warn("%s: disagrees about version of symbol %s\\n",
\t       info->name, symname);
\treturn 0;"""
    new_bad = """bad_version:
#ifdef CONFIG_UD710_ALLOW_VENDOR_KO
\tpr_warn_once("%s: ignoring symbol CRC mismatch for %s\\n",
\t\t     info->name, symname);
\treturn 1;
#else
\tpr_warn("%s: disagrees about version of symbol %s\\n",
\t       info->name, symname);
\treturn 0;
#endif"""
    assert old_bad in txt, "bad_version block not found"
    txt = txt.replace(old_bad, new_bad, 1)

    old_magic = """\tif (has_crcs) {
\t\tamagic += strcspn(amagic, " ");
\t\tbmagic += strcspn(bmagic, " ");
\t}"""
    new_magic = """#ifdef CONFIG_UD710_ALLOW_VENDOR_KO
\tamagic += strcspn(amagic, " ");
\tbmagic += strcspn(bmagic, " ");
#else
\tif (has_crcs) {
\t\tamagic += strcspn(amagic, " ");
\t\tbmagic += strcspn(bmagic, " ");
\t}
#endif"""
    assert old_magic in txt, "same_magic block not found"
    txt = txt.replace(old_magic, new_magic, 1)
    return txt

patch_file("kernel/module.c", patch_module_c)

# 6. scripts/dtc/Makefile: this tree mixes a post-5.x dtc with a 4.14 kbuild.
#    4.14's scripts/Makefile.host honours HOSTLOADLIBES_<prog>; the vendor Makefile
#    sets HOSTLDLIBS_dtc (a 5.x name), so -lyaml never reaches the linker and dtc
#    fails with ~28 undefined yaml_* symbols once /usr/include/yaml.h exists.
#    YAML output is irrelevant for building Image -> pin NO_YAML, drop yamltree.
def patch_dtc_makefile(txt):
    pat = re.compile(
        r"ifeq\s*\(\$\(wildcard /usr/include/yaml\.h\),\)\s*\n"
        r".*?\nendif\s*\n", re.S)
    new = (
        "# CB-X2: force NO_YAML. This tree ships post-5.x dtc helpers but builds\n"
        "# with a 4.14 kbuild, where HOSTLDLIBS_dtc is ignored (the 4.14 name is\n"
        "# HOSTLOADLIBES_<prog>), so -lyaml never reaches the linker and dtc dies\n"
        "# with undefined yaml_* symbols. YAML output is unused for Image.\n"
        "HOST_EXTRACFLAGS += -DNO_YAML\n"
    )
    new_txt, n = pat.subn(new, txt, count=1)
    if n != 1:
        raise SystemExit("scripts/dtc/Makefile: yaml block not found")
    return new_txt

patch_file("scripts/dtc/Makefile", patch_dtc_makefile)

# 7. drivers/devfreq/sprd/Makefile: the trace header is included as
#    "./sprd_dfs_trace.h" from include/trace/define_trace.h, which only resolves
#    when the source directory is on the include path. The Android build got that
#    for free; a standalone `make` does not, so add it explicitly.
def patch_devfreq_makefile(txt):
    if "subdir-ccflags-y" in txt:
        return txt
    return txt + "\nsubdir-ccflags-y += -I$(srctree)/$(src)\n"

patch_file("drivers/devfreq/sprd/Makefile", patch_devfreq_makefile)
# 8. include/linux/power/charger-manager.h has two genuine defects that the
#    Android build papered over:
#      a) a struct member missing its semicolon:
#           u32 discharging_max_duration_ms
#           u32 charge_voltage_max;
#      b) `#elif CONFIG_BESTSERVICE_CHARGER_MANAGER` uses an undefined macro,
#         which trips -Werror=undef.
def patch_charger_manager_h(txt):
    # Tolerate any whitespace/blank lines around the field; only add the ';' once.
    if "discharging_max_duration_ms;" not in txt:
        patched, n = re.subn(r"(u32\s+discharging_max_duration_ms)(?!\s*;)",
                             r"\1;", txt, count=1)
        if n != 1:
            raise SystemExit("charger-manager.h: discharging_max_duration_ms field not found")
        txt = patched

    old_guard = "#elif CONFIG_BESTSERVICE_CHARGER_MANAGER"
    new_guard = "#elif defined(CONFIG_BESTSERVICE_CHARGER_MANAGER)"
    if old_guard in txt:
        txt = txt.replace(old_guard, new_guard, 1)
    return txt

patch_file("include/linux/power/charger-manager.h", patch_charger_manager_h)
# 9. Some SPRD vendor directories include their own headers with a bare
#    `#include "sfp.h"` / `"sprd_dfs_trace.h"` and rely on the Android build
#    having added the directory to the include path. `subdir-ccflags-y` covers
#    the directory and all of its subdirectories in kbuild.
def ensure_local_include(rel_makefile):
    def _patch(txt):
        if "subdir-ccflags-y" in txt:
            return txt
        return txt + "\nsubdir-ccflags-y += -I$(srctree)/$(src)\n"
    patch_file(rel_makefile, _patch)

for _mk in (
    "drivers/staging/sprd/Makefile",
    "drivers/staging/sprd/sfp/Makefile",
):
    try:
        ensure_local_include(_mk)
    except SystemExit:
        print("skip (missing): " + _mk)