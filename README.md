# CB-X2 (UNISOC UD710-AB) 4.14.98 超频 / 调压 / 温控 / 真·内存扩展

本仓库**只放补丁、配置与 CI**，不镜像几十万文件的完整内核树。
CI 会在 GitHub Actions 上浅克隆科大讯飞官方开源内核
[`iflytek/Kernel_OpenSource@android_9_kernel_UD710`](https://github.com/iflytek/Kernel_OpenSource/tree/android_9_kernel_UD710)
（版本正好是 **`4.14.98`**，与原厂机器 `4.14.98-gab0da1b3c98f-dirty` 同源），
打上本仓库补丁后编译出 `Image`。

---

## 一、这套东西做了什么

| 目标 | 实现方式 |
|---|---|
| **CPU 最高频率提高，但仍走正常调度** | 不改 governor、不锁频、**也不改 DTB 的 OPP 行**。原厂 `dvfs-tbl` 的顶档映射 MPLL 硬件索引 **5**，所以直接把索引 5 的分频值改大：A55 `1820 → 1976 MHz`、A75 `1820 → 2028 MHz`（开机默认），索引 6/7 作为备用槽预填 `2106 / 2184 / 2314 MHz`，可运行时切换。governor 仍在原有档位间正常升降 |
| **CPU / GPU 电压可运行时调整** | 新增 `/sys/kernel/ud710_oc/*` 节点，直接改硬件 gear 表与 `TOP_DVFS_APB` 寄存器 |
| **GPU 突破 800 MHz** | 启动时把 `gpll` 从 800 MHz 提到 960 MHz（GPU 最高档 idx10 用的就是这个 PLL） |
| **硬件温控墙可调** | `sprd_thermal` 增加 `sprd_thermal_set_otp_temp()`，OTP 门槛默认仍是 120 °C，可在 75–165 °C 或直接关闭 |
| **原厂 19 个 vendor 模块继续可用** | `kernel/module.c` 在 `CONFIG_UD710_ALLOW_VENDOR_KO` 下放宽 CRC / vermagic 比对，保证 `pvrsrvkm.ko`、`sprdwl_ng.ko` 等照常 `insmod` |
| **真·内存扩展（非假扩展）** | 打开 `CONFIG_ZRAM_WRITEBACK` + `CONFIG_ZRAM_MEMORY_TRACKING`，把 ZRAM 冷页真写到 eMMC 的空闲 `/cache` 分区 |

> ⚠️ 未改动任何会破坏 PMIC 电压编码的私有数据表：
> 原厂 `322a8000.cpudvfs-dev` 会打印 `No matched private driver data found`，
> 此时调压完全走 DTB 里的 I2C 原始 gear 值（10 mV 步进）。
> 若强行绑定 `ud710_dvfs_private_data`，内核会用 SC2730 的 3.125 mV 编码
> 覆盖 I2C PMIC 的 gear，**会把电压算错**。补丁里显式保留了「不绑定」。

---

## 二、新增 sysfs 接口一览

全部位于 `/sys/kernel/ud710_oc/`（需 root）：

> **索引语义（来自工厂 DTB 的 dvfs 表解码）**
> - `cpu0_mpll_mhz`（A55）：表内 mpll 列用到 **0..5**，**顶档 = 索引 5**。
> - `cpu1_mpll_mhz`（A75）：表内 mpll 列只用到 **0..3**，**顶档 = 索引 3**。
> - 其余槽位（A75 的 4..7、A55 的 6..7）dvfs 表不引用，作为备用值预填，
>   先改表、再改槽位才能生效；要“抬顶档”就改上面那一个索引。
>| 节点 | 方向 | 含义 |
|---|---|---|
| `status` | 只读 | 关键状态汇总（当前各索引、GPU 实测频率、当前 GPU 电压档） |
| `cpu0_mpll_mhz` | 读写 | A55 小核 8 个 PLL 档位（MHz，空格分隔） |
| `cpu1_mpll_mhz` | 读写 | A75 大核 8 个 PLL 档位 |
| `scu_mpll_mhz` | 读写 | SCU/L3 8 个 PLL 档位 |
| `cpu0_grades_mv` | 读写 | A55 供电 7 档 gear（mV，必须单调不减，600–1350） |
| `cpu1_grades_mv` | 读写 | A75 供电 7 档 gear（mV，600–1400） |
| `gpu_gpll_mhz` | 读写 | GPLL 频率（384–1300 MHz） |
| `gpu_grades_mv` | 读写 | GPU 4 档电压（mV，550–1100） |
| `gpu_core_vol_idx` | 读写 | 8 个 GPU 频点各自使用哪一档电压（0–3） |
| `thermal_otp_c` | 读写 | 硬件 OTP 门槛（°C）；写 `0` = 关 AON 过热告警 |

示例：

```sh
su -c 'cat /sys/kernel/ud710_oc/status'

# 大核顶档拉到 2314 MHz（其余档位不动）
su -c 'echo "1228 1482 1536 1742 1794 2028 2184 2314" > /sys/kernel/ud710_oc/cpu1_mpll_mhz'

# 给 2314 MHz 那一档配 1050 mV（原厂 DTB 已是安全值）
su -c 'echo "750 830 900 920 970 1020 1050" > /sys/kernel/ud710_oc/cpu1_grades_mv'

# GPU 提到 960 MHz，并把最高档电压抬到 850 mV
su -c 'echo 960 > /sys/kernel/ud710_oc/gpu_gpll_mhz'
su -c 'echo "700 750 800 850" > /sys/kernel/ud710_oc/gpu_grades_mv'

# 硬件 OTP 墙从 120 抬到 130 °C
su -c 'echo 130 > /sys/kernel/ud710_oc/thermal_otp_c'
```

---

## 三、配套 APK（免 Gradle、离线构建）

源码在 `apk/`，构建产物可直接安装：

- `CBX2_OC_v1.0.apk`（已签名，包名 `com.cbx2.oc`，minSdk 21 / targetSdk 28）
- 功能：检测 root → 逐项「读 / 写」上述节点 → 实时显示 20 个 thermal zone 温度
- 全程走 `su -c`，不申请任何多余权限

构建方式（本机已验证通过）：

```powershell
aapt2 link -o base.apk --manifest AndroidManifest.xml -I android.jar
javac -encoding UTF-8 -source 8 -target 8 -bootclasspath android.jar -d classes src\**
d8 --lib android.jar --min-api 21 --output dex classes\**
# 把 classes.dex 塞进 base.apk → zipalign -f 4 → apksigner sign
```

---

## 四、真·内存扩展（不是安卓那个假「扩展内存」）

原厂 `# CONFIG_ZRAM_WRITEBACK is not set`，且 `/cache` 分区 **2.8 GB 完全空闲**。
补丁打开后：

```sh
# 1) 用 /cache 里的一个文件做 ZRAM 后端（不用改分区表，不碰 /data）
su -c 'dd if=/dev/zero of=/cache/zram_swap bs=1M count=2048'

# 2) 把 zram0 重新按 2 GB 后端初始化
su -c 'swapoff /dev/block/zram0'
su -c 'echo 1 > /sys/block/zram0/reset'
su -c 'echo 2048M > /sys/block/zram0/disksize'
su -c 'echo /cache/zram_swap > /sys/block/zram0/backing_dev'
su -c 'mkswap /dev/block/zram0'
su -c 'swapon /dev/block/zram0'
```

这样「冷且不可压缩」的页会真落到 eMMC，前台活跃页仍在 4 GB LPDDR4X 里，
比原厂「纯内存压缩、满了就杀后台」强得多。

> 提醒：eMMC 5.1 随机写延迟在毫秒级，任何方案都不可能把闪存变成 DRAM。
> 该方案只做「冷页置换」，不要让热数据走闪存，否则会卡顿 + 加速磨损。

---

## 五、安全边界

- **默认电压不变**：补丁不改 DTB 里原厂 gear（`750…1050 mV`），改电压必须你手动写节点。
- **`CONFIG_LOCALVERSION` 固定为 `-gab0da1b3c98f-dirty`**，与原厂一致，
  便于 vendor 模块识别。
- **CI 只产出 `Image`**，不含 `misc/miscdata/persist/protect/nv*/modem` 等任何带设备身份的分区内容。
- 打包/刷机仍走既有的 `pack_v19.py` + `verify_ud710_boot.py`（AVB `SHA256_RSA4096`，分区 36,700,160 字节）。
