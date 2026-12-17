# LAST BUILD

- commit: d9fec048835e0a81a4d6bd364212e9bc0ccb0d96
- job status: failure
- compile step outcome: failure

```
--- CC ---
/usr/bin/aarch64-linux-gnu-gcc-9
/usr/bin/gcc-9
--- tail of build.log (last 400 lines) ---
scripts/kconfig/conf  --silentoldconfig Kconfig
drivers/input/touchscreen/Kconfig:15: can't open file "drivers/input/touchscreen/elan/KERNEL_DIFF_CONFIG_COMMON"
make[2]: *** [scripts/kconfig/Makefile:40: silentoldconfig] Error 1
make[1]: *** [Makefile:526: silentoldconfig] Error 2
make: *** No rule to make target 'include/config/auto.conf', needed by 'include/config/kernel.release'.  Stop.
```
