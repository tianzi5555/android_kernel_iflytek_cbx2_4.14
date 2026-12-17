package com.cbx2.oc;

import android.app.Activity;
import android.graphics.Color;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;

/**
 * CB-X2 (UNISOC UD710) runtime OC / UV / thermal control panel.
 *
 * Requires root (su). Talks to /sys/kernel/ud710_oc/* exposed by the
 * patched 4.14.98 kernel (drivers/soc/sprd/ud710_oc.c).
 */
public class MainActivity extends Activity {

    private static final String OC_DIR = "/sys/kernel/ud710_oc/";

    private final Handler ui = new Handler(Looper.getMainLooper());
    private TextView logView;
    private TextView tempView;
    private boolean rootOk;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        ScrollView scroll = new ScrollView(this);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(12), dp(12), dp(12), dp(12));
        scroll.addView(root);

        TextView title = new TextView(this);
        title.setText("CB-X2 / UD710 4.14.98 超频·调压 控制台");
        title.setTextSize(18);
        title.setTextColor(Color.WHITE);
        root.addView(title);

        TextView hint = new TextView(this);
        hint.setText("需要 Root。所有写入立即作用于硬件寄存器；\n"
                + "建议先用“读取”确认当前值，再小幅修改。");
        hint.setTextSize(12);
        hint.setTextColor(0xFFAAAAAA);
        root.addView(hint);

        tempView = new TextView(this);
        tempView.setTextColor(0xFF80D080);
        tempView.setTextSize(12);
        tempView.setPadding(0, dp(8), 0, dp(8));
        root.addView(tempView);

        addButton(root, "① 检查 Root 并读取全部状态", new Runnable() {
            public void run() {
                doRefresh();
            }
        });

        // ---- CPU frequency ----
        addHeader(root, "CPU 频率（8 个硬件 PLL 档位，单位 MHz，空格分隔）");
        addRow(root, "A55 小核 cpu0_mpll_mhz", "614 768 962 1144 1228 1482 1976 2106",
                "cpu0_mpll_mhz", true);
        addRow(root, "A75 大核 cpu1_mpll_mhz", "1228 1482 1536 1742 1794 2028 2184 2314",
                "cpu1_mpll_mhz", true);
        addRow(root, "SCU/L3 scu_mpll_mhz", "520 650 768 858 962 1118 1248 1404",
                "scu_mpll_mhz", true);

        // ---- CPU voltage ----
        addHeader(root, "CPU 电压（7 档硬件 gear，单位 mV；必须单调递增）");
        addRow(root, "A55 cpu0_grades_mv", "750 750 759 815 843 921 1050",
                "cpu0_grades_mv", true);
        addRow(root, "A75 cpu1_grades_mv", "750 830 900 920 970 1000 1050",
                "cpu1_grades_mv", true);

        // ---- GPU ----
        addHeader(root, "GPU（GPLL 单值 MHz；电压 4 档 mV；电压档索引 8 个 0-3）");
        addRow(root, "GPLL gpu_gpll_mhz", "960", "gpu_gpll_mhz", false);
        addRow(root, "GPU 电压 gpu_grades_mv", "700 750 800 850",
                "gpu_grades_mv", false);
        addRow(root, "GPU 电压索引 gpu_core_vol_idx", "0 1 2 3 3 3 3 3",
                "gpu_core_vol_idx", true);

        // ---- thermal ----
        addHeader(root, "温控（硬件 OTP 门槛，单位 °C；填 0 = 关闭 AON 过热告警）");
        addRow(root, "thermal_otp_c", "130", "thermal_otp_c", false);

        // ---- log ----
        logView = new TextView(this);
        logView.setTextSize(11);
        logView.setTextColor(0xFFE0E0A0);
        logView.setPadding(0, dp(12), 0, 0);
        root.addView(logView);

        setContentView(scroll);

        // root check on start
        new Thread(new Runnable() {
            public void run() {
                rootOk = hasRoot();
                ui.post(new Runnable() {
                    public void run() {
                        if (!rootOk) {
                            toast("未获得 Root，功能不可用");
                            append("!! 未获得 Root 权限（su 不可用）");
                        } else {
                            append("Root 已就绪");
                        }
                        refreshTemps();
                    }
                });
            }
        }).start();
    }

    // ---------------- UI helpers ----------------

    private int dp(int v) {
        return (int) (v * getResources().getDisplayMetrics().density);
    }

    private void addHeader(LinearLayout parent, String text) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextSize(13);
        tv.setTextColor(0xFF66CCFF);
        tv.setPadding(0, dp(14), 0, dp(4));
        parent.addView(tv);
    }

    private Button addButton(LinearLayout parent, String text, final Runnable action) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        b.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) {
                new Thread(new Runnable() {
                    public void run() {
                        action.run();
                    }
                }).start();
            }
        });
        parent.addView(b);
        return b;
    }

    /** One row: label + edit box + [读取] + [写入]. */
    private void addRow(LinearLayout parent, final String label,
                        String defaultValue, final String node, boolean multi) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setPadding(0, dp(6), 0, dp(2));

        TextView tv = new TextView(this);
        tv.setText(label);
        tv.setTextSize(12);
        tv.setTextColor(0xFFCCCCCC);
        row.addView(tv);

        LinearLayout line = new LinearLayout(this);
        line.setOrientation(LinearLayout.HORIZONTAL);
        line.setGravity(Gravity.CENTER_VERTICAL);

        final EditText et = new EditText(this);
        et.setText(defaultValue);
        et.setTextSize(12);
        et.setSingleLine(true);
        et.setInputType(InputType.TYPE_CLASS_TEXT);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        line.addView(et, lp);

        Button rb = new Button(this);
        rb.setText("读");
        rb.setAllCaps(false);
        rb.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) {
                new Thread(new Runnable() {
                    public void run() {
                        try {
                            final String val = shRead(OC_DIR + node);
                            ui.post(new Runnable() {
                                public void run() {
                                    et.setText(val.trim());
                                    append(label + " <= " + val.trim());
                                }
                            });
                        } catch (Exception e) {
                            report("读取 " + node, e);
                        }
                    }
                }).start();
            }
        });
        line.addView(rb);

        Button wb = new Button(this);
        wb.setText("写");
        wb.setAllCaps(false);
        wb.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) {
                final String value = et.getText().toString().trim();
                new Thread(new Runnable() {
                    public void run() {
                        try {
                            shWrite(OC_DIR + node, value);
                            final String after = shRead(OC_DIR + node).trim();
                            ui.post(new Runnable() {
                                public void run() {
                                    append(label + " := " + value + "  (回读: " + after + ")");
                                    toast("已写入 " + label);
                                    refreshTemps();
                                }
                            });
                        } catch (Exception e) {
                            report("写入 " + node, e);
                        }
                    }
                }).start();
            }
        });
        line.addView(wb);

        row.addView(line);
        parent.addView(row);
    }

    // ---------------- actions ----------------

    private void doRefresh() {
        try {
            if (!hasRoot()) {
                ui.post(new Runnable() {
                    public void run() {
                        append("!! 没有 Root");
                        toast("没有 Root");
                    }
                });
                return;
            }
            final String status = shRead(OC_DIR + "status");
            final StringBuilder sb = new StringBuilder();
            String[] nodes = {
                    "cpu0_mpll_mhz", "cpu1_mpll_mhz", "scu_mpll_mhz",
                    "cpu0_grades_mv", "cpu1_grades_mv",
                    "gpu_gpll_mhz", "gpu_grades_mv", "gpu_core_vol_idx",
                    "thermal_otp_c"
            };
            for (String n : nodes) {
                try {
                    sb.append("[").append(n).append("] ")
                      .append(shRead(OC_DIR + n).trim()).append("\n");
                } catch (Exception e) {
                    sb.append("[").append(n).append("] <读失败>\n");
                }
            }
            final String all = sb.toString();
            ui.post(new Runnable() {
                public void run() {
                    append("---- 硬件状态 ----\n" + status.trim()
                            + "\n---- 节点回读 ----\n" + all);
                    refreshTemps();
                }
            });
        } catch (Exception e) {
            report("刷新", e);
        }
    }

    private void refreshTemps() {
        List<String> out = new ArrayList<String>();
        for (int i = 0; i < 40; i++) {
            String base = "/sys/class/thermal/thermal_zone" + i + "/";
            try {
                String type = shRead(base + "type").trim();
                String t = shRead(base + "temp").trim();
                if (type.length() > 0 && t.length() > 0) {
                    int mc = Integer.parseInt(t.trim());
                    out.add(type + "=" + (mc / 1000.0f) + "C");
                }
            } catch (Exception ignore) {
                // zone missing
            }
        }
        final String s = out.isEmpty() ? "(无温度节点)" : join(out);
        ui.post(new Runnable() {
            public void run() {
                tempView.setText(s);
            }
        });
    }

    private String join(List<String> l) {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < l.size(); i++) {
            if (i > 0) sb.append("  ");
            sb.append(l.get(i));
            if (i % 3 == 2) sb.append("\n");
        }
        return sb.toString();
    }

    private void append(String msg) {
        ui.post(new Runnable() {
            public void run() {
                logView.setText(logView.getText() + "\n" + msg);
            }
        });
    }

    private void toast(String msg) {
        Toast.makeText(this, msg, Toast.LENGTH_SHORT).show();
    }

    private void report(String what, Exception e) {
        final String m = "!! " + what + " 失败: " + e.getMessage();
        ui.post(new Runnable() {
            public void run() {
                append(m);
                Toast.makeText(MainActivity.this, m, Toast.LENGTH_LONG).show();
            }
        });
    }

    // ---------------- root shell ----------------

    private static final String SU = "su";

    private boolean hasRoot() {
        try {
            String id = runCmd("id").trim();
            return id.contains("uid=0");
        } catch (Exception e) {
            return false;
        }
    }

    private String shRead(String path) throws Exception {
        String escaped = path.replace("'", "'\\''");
        return runCmd("cat '" + escaped + "' 2>/dev/null");
    }

    private void shWrite(String path, String value) throws Exception {
        StringBuilder sb = new StringBuilder();
        sb.append("echo '").append(value.replace("'", "'\\''")).append("' > '")
          .append(path.replace("'", "'\\''")).append("'");
        String res = runCmd(sb.toString());
        if (res.contains("Permission denied") || res.contains("No such file")) {
            throw new Exception(res.trim());
        }
    }

    /** Runs `su -c CMD` and returns combined stdout (+stderr). */
    private String runCmd(String cmd) throws Exception {
        Process p = Runtime.getRuntime().exec(new String[]{SU, "-c", cmd});
        StringBuilder out = new StringBuilder();

        Thread t1 = drain(p.getInputStream(), out);
        Thread t2 = drain(p.getErrorStream(), out);
        t1.start();
        t2.start();

        try {
            p.waitFor();
        } catch (InterruptedException e) {
            p.destroy();
        }
        t1.join(500);
        t2.join(500);
        return out.toString();
    }

    private Thread drain(final java.io.InputStream is, final StringBuilder sb) {
        Thread t = new Thread(new Runnable() {
            public void run() {
                try {
                    BufferedReader r = new BufferedReader(new InputStreamReader(is));
                    String line;
                    while ((line = r.readLine()) != null) {
                        sb.append(line).append('\n');
                    }
                } catch (Exception ignore) {
                    // ignore
                }
            }
        });
        return t;
    }
}
