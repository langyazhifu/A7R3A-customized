package com.a7r3a.sa2injector;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.method.ScrollingMovementMethod;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.security.MessageDigest;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;

public class MainActivity extends Activity {
    private UsbBridge usbBridge;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final AtomicBoolean busy = new AtomicBoolean(false);

    private TextView statusText;
    private TextView logText;
    private ScrollView logScroll;
    private Button btnInject, btnUnload, btnStatus, btnRefresh;
    private final StringBuilder logBuffer = new StringBuilder();

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Window w = getWindow();
        w.addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        w.setStatusBarColor(Color.parseColor("#0B0F14"));
        w.setNavigationBarColor(Color.parseColor("#0B0F14"));

        usbBridge = new UsbBridge(this);
        setContentView(buildUi());
        logLine("[*] A7R3A SA2 注入器 v1.3.1-SA2（包名 " + getPackageName() + "，仅支持 fw 37161_01.2021032401）");
        logLine("[*] 使用方法：OTG 线连接手机与已开机的相机（USB 设为「大容量存储」），点击下方绿色按钮。");
        refreshUsbStatus();

        // If launched via USB attach, request permission early so first tap is instant.
        Intent in = getIntent();
        if (in != null && UsbManager.ACTION_USB_DEVICE_ATTACHED.equals(in.getAction())) {
            logLine("[*] 由 USB 相机接入事件启动");
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        refreshUsbStatus();
    }

    @Override
    protected void onResume() {
        super.onResume();
        refreshUsbStatus();
    }

    @Override
    protected void onDestroy() {
        if (usbBridge != null) usbBridge.close();
        super.onDestroy();
    }

    private int dp(int v) { return (int) (v * getResources().getDisplayMetrics().density + 0.5f); }

    private GradientDrawable rounded(int color, int radiusDp) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(dp(radiusDp));
        return g;
    }

    private Button makeButton(String text, String bgHex) {
        Button b = new Button(this);
        b.setText(text);
        b.setTextColor(Color.WHITE);
        b.setTextSize(15);
        b.setAllCaps(false);
        b.setBackground(rounded(Color.parseColor(bgHex), 10));
        b.setPadding(dp(10), dp(12), dp(10), dp(12));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(52));
        lp.setMargins(0, dp(8), 0, dp(4));
        b.setLayoutParams(lp);
        return b;
    }

    private View buildUi() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.parseColor("#0D1117"));
        root.setPadding(dp(14), dp(12), dp(14), dp(12));

        TextView title = new TextView(this);
        title.setText("A7R3A 手机一键注入");
        title.setTextColor(Color.WHITE);
        title.setTextSize(22);
        title.setTypeface(null, android.graphics.Typeface.BOLD);
        root.addView(title);

        TextView sub = new TextView(this);
        sub.setText("V1.80 + SA2 全功能版（景深/线性合成、焦点A/B、定时B门、包围、延时、长按调EV、SD参数记忆、LUT）");
        sub.setTextColor(Color.parseColor("#9DA7B3"));
        sub.setTextSize(12);
        sub.setPadding(0, dp(4), 0, dp(2));
        root.addView(sub);

        TextView tag = new TextView(this);
        tag.setText("纯 RAM 注入 · 绝不写机身 Flash · 断电/拔电池约 10 秒彻底还原");
        tag.setTextColor(Color.parseColor("#4ADE80"));
        tag.setTextSize(12);
        tag.setPadding(0, 0, 0, dp(6));
        root.addView(tag);

        LinearLayout statusRow = new LinearLayout(this);
        statusRow.setOrientation(LinearLayout.HORIZONTAL);
        statusRow.setBackground(rounded(Color.parseColor("#161B22"), 8));
        statusRow.setPadding(dp(10), dp(6), dp(8), dp(6));
        statusText = new TextView(this);
        statusText.setTextSize(13);
        statusText.setTextColor(Color.parseColor("#E6EDF3"));
        statusText.setLayoutParams(new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        statusRow.addView(statusText);

        btnRefresh = new Button(this);
        btnRefresh.setText("刷新USB");
        btnRefresh.setTextSize(12);
        btnRefresh.setAllCaps(false);
        btnRefresh.setBackground(rounded(Color.parseColor("#30363D"), 6));
        btnRefresh.setTextColor(Color.WHITE);
        btnRefresh.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) { refreshUsbStatus(); }
        });
        statusRow.addView(btnRefresh);
        root.addView(statusRow);

        btnInject = makeButton("① 一键注入 SA2（自动识别并卸载旧版）", "#16A34A");
        btnInject.setTextSize(16);
        btnInject.setTypeface(null, android.graphics.Typeface.BOLD);
        btnInject.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) { doInject(); }
        });
        root.addView(btnInject);

        LinearLayout row2 = new LinearLayout(this);
        row2.setOrientation(LinearLayout.HORIZONTAL);
        btnUnload = makeButton("② 卸载当前模块", "#D97706");
        btnStatus = makeButton("查看相机状态/日志", "#2563EB");
        LinearLayout.LayoutParams lpL = new LinearLayout.LayoutParams(0, dp(52), 1f);
        lpL.setMargins(0, dp(6), dp(4), dp(4));
        btnUnload.setLayoutParams(lpL);
        LinearLayout.LayoutParams lpR = new LinearLayout.LayoutParams(0, dp(52), 1f);
        lpR.setMargins(dp(4), dp(6), 0, dp(4));
        btnStatus.setLayoutParams(lpR);
        btnUnload.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) { doUnload(); }
        });
        btnStatus.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) { doStatus(); }
        });
        row2.addView(btnUnload);
        row2.addView(btnStatus);
        root.addView(row2);

        TextView tips = new TextView(this);
        tips.setText("首次弹 USB 权限框请点「允许」（可勾选默认）。注入成功后直接拔 OTG 线即可拍摄，无需重启相机。");
        tips.setTextColor(Color.parseColor("#8B949E"));
        tips.setTextSize(11.5f);
        tips.setPadding(0, dp(4), 0, dp(2));
        root.addView(tips);

        LinearLayout logHeader = new LinearLayout(this);
        logHeader.setOrientation(LinearLayout.HORIZONTAL);
        TextView lh = new TextView(this);
        lh.setText("过程日志");
        lh.setTextColor(Color.parseColor("#C9D1D9"));
        lh.setTextSize(13);
        lh.setTypeface(null, android.graphics.Typeface.BOLD);
        lh.setLayoutParams(new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        logHeader.addView(lh);

        TextView copyBtn = new TextView(this);
        copyBtn.setText("  复制全部日志  ");
        copyBtn.setTextColor(Color.parseColor("#58A6FF"));
        copyBtn.setTextSize(12);
        copyBtn.setPadding(dp(6), dp(4), dp(2), dp(4));
        copyBtn.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) {
                ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
                cm.setPrimaryClip(ClipData.newPlainText("inject-log", logBuffer.toString()));
                Toast.makeText(MainActivity.this, "日志已复制到剪贴板", Toast.LENGTH_SHORT).show();
            }
        });
        logHeader.addView(copyBtn);
        root.addView(logHeader);

        logScroll = new ScrollView(this);
        logScroll.setBackground(rounded(Color.parseColor("#010409"), 8));
        LinearLayout.LayoutParams scrollLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        scrollLp.setMargins(0, dp(4), 0, 0);
        logScroll.setLayoutParams(scrollLp);

        logText = new TextView(this);
        logText.setTextColor(Color.parseColor("#D1D5DB"));
        logText.setTextSize(11.5f);
        logText.setTypeface(android.graphics.Typeface.MONOSPACE);
        logText.setPadding(dp(10), dp(8), dp(10), dp(8));
        logText.setMovementMethod(new ScrollingMovementMethod());
        logScroll.addView(logText);
        root.addView(logScroll);

        return root;
    }

    private void refreshUsbStatus() {
        if (usbBridge == null || statusText == null) return;
        UsbDevice d = usbBridge.findSonyDevice();
        if (d == null) {
            statusText.setText("USB 状态：未检测到索尼相机（请检查 OTG 与相机开机状态）");
            statusText.setTextColor(Color.parseColor("#FBBF24"));
        } else {
            String mode = (d.getProductId() == 0x0d99) ? "大容量存储 (MSC)" : (d.getProductId() == 0x0336 || d.getProductId() == 0x02a9) ? "Service Mode（可直接注入）" : "其他模式";
            boolean perm = ((UsbManager) getSystemService(Context.USB_SERVICE)).hasPermission(d);
            statusText.setText(String.format("已发现索尼相机 PID=%04X · %s · 权限:%s", d.getProductId(), mode, perm ? "已授予" : "点击注入时申请"));
            statusText.setTextColor(Color.parseColor("#4ADE80"));
        }
    }

    private void setButtonsEnabled(boolean enabled) {
        btnInject.setEnabled(enabled);
        btnUnload.setEnabled(enabled);
        btnStatus.setEnabled(enabled);
        btnRefresh.setEnabled(enabled);
        btnInject.setAlpha(enabled ? 1f : 0.5f);
    }

    private void logLine(final String msg) {
        final String line = msg + "\n";
        synchronized (logBuffer) {
            logBuffer.append(line);
            if (logBuffer.length() > 150000) {
                logBuffer.delete(0, logBuffer.length() - 120000);
            }
        }
        mainHandler.post(new Runnable() {
            public void run() {
                logText.append(line);
                logScroll.post(new Runnable() {
                    public void run() {
                        logScroll.fullScroll(View.FOCUS_DOWN);
                    }
                });
            }
        });
    }

    private interface Job {
        String run(InjectorCore.Logger logger) throws Exception;
    }

    private void startJob(String label, final Job job, final boolean showVerdictDialog) {
        if (!busy.compareAndSet(false, true)) {
            Toast.makeText(this, "任务正在执行中，请稍候...", Toast.LENGTH_SHORT).show();
            return;
        }
        setButtonsEnabled(false);
        logLine("\n======== " + new SimpleDateFormat("HH:mm:ss", Locale.US).format(new Date()) + " 开始：" + label + " ========");
        new Thread(new Runnable() {
            public void run() {
                String result;
                boolean ok;
                try {
                    result = job.run(new InjectorCore.Logger() {
                        public void log(String msg) { logLine(msg); }
                    });
                    ok = true;
                } catch (Throwable t) {
                    String m = t.getMessage() != null ? t.getMessage() : t.toString();
                    logLine("[X] 失败: " + m);
                    result = "操作未完成：" + m + "\n\n排查建议：\n1. 确认相机 USB 连接为「大容量存储」（非 MTP/遥控）\n2. 换一根支持 OTG 数据传输的线、重插手机 OTG 口\n3. 若提示旧 ABI 内核模块或反复异常，关机并拔电池约 10 秒彻底断电后重试\n（全程纯 RAM，不会损坏机身固件）";
                    ok = false;
                }
                final String msg = result;
                final boolean success = ok;
                mainHandler.post(new Runnable() {
                    public void run() {
                        busy.set(false);
                        setButtonsEnabled(true);
                        refreshUsbStatus();
                        if (showVerdictDialog || !success) {
                            AlertDialog dlg = new AlertDialog.Builder(MainActivity.this)
                                    .setTitle(success ? "✓ 操作成功" : "✕ 操作提示")
                                    .setMessage(msg)
                                    .setPositiveButton("好的", null)
                                    .create();
                            dlg.show();
                        }
                    }
                });
            }
        }, "sa2-inject-worker").start();
    }

    private byte[] readAsset(String name) throws Exception {
        InputStream is = getAssets().open(name);
        try {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[65536];
            int n;
            while ((n = is.read(buf)) > 0) out.write(buf, 0, n);
            return out.toByteArray();
        } finally {
            is.close();
        }
    }

    private void doInject() {
        startJob("一键注入 SA2", new Job() {
            public String run(InjectorCore.Logger logger) throws Exception {
                byte[] soBytes = readAsset("addon_lut_sa.so");
                byte[] koBytes = readAsset("a7r3_fl4_r3a.ko");
                byte[] hudBytes = readAsset("dual_hud_payload.bin");
                String sha = sha256Hex(soBytes);
                logger.log("[*] 内置模块: .so " + soBytes.length + " B SHA-256=" + sha
                        + " | .ko " + koBytes.length + " B SHA-256=" + sha256Hex(koBytes)
                        + " | payload " + hudBytes.length + " B");
                InjectorCore.SenserSession s = usbBridge.openTerminalSession(logger);
                try {
                    return InjectorCore.deploySa2(s, soBytes, koBytes, hudBytes, logger);
                } finally {
                    s.close();
                    logger.log("[*] 已释放手机 USB 连接（相机 RAM 内模块继续运行）");
                }
            }
        }, true);
    }

    private void doUnload() {
        startJob("干净卸载当前模块", new Job() {
            public String run(InjectorCore.Logger logger) throws Exception {
                InjectorCore.SenserSession s = usbBridge.openTerminalSession(logger);
                try {
                    InjectorCore.quitAndClean(s, logger);
                    return "已卸载当前相机 RAM 中运行的扩展并清理标记。\nFL4 内核 LUT 驱动按设计保留在 RAM 中供复用；如需彻底清零请拔电池约 10 秒。";
                } finally {
                    s.close();
                }
            }
        }, true);
    }

    private void doStatus() {
        startJob("读取相机运行状态", new Job() {
            public String run(InjectorCore.Logger logger) throws Exception {
                InjectorCore.SenserSession s = usbBridge.openTerminalSession(logger);
                try {
                    String st = InjectorCore.readStatus(s);
                    logger.log("\n" + st);
                    return "状态详情已输出到下方日志区（可点击「复制全部日志」发给我分析）。";
                } finally {
                    s.close();
                }
            }
        }, false);
    }

    private static String sha256Hex(byte[] data) throws Exception {
        byte[] h = MessageDigest.getInstance("SHA-256").digest(data);
        StringBuilder sb = new StringBuilder();
        for (byte b : h) sb.append(String.format("%02x", b & 0xff));
        return sb.toString();
    }
}
