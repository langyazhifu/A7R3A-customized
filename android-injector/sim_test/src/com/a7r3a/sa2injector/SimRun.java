package com.a7r3a.sa2injector;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.res.AssetManager;
import android.hardware.usb.SimUsbTransport;
import android.os.Bundle;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.TextView;

import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Drives the REAL MainActivity UI, click handlers, background jobs and dialogs
 * against the Python camera/OTG simulator over TCP.
 */
public final class SimRun {
    private static TextView findLogView(Activity act) throws Exception {
        Field f = MainActivity.class.getDeclaredField("logText");
        f.setAccessible(true);
        return (TextView) f.get(act);
    }

    private static boolean readBusy(MainActivity act) throws Exception {
        Field f = MainActivity.class.getDeclaredField("busy");
        f.setAccessible(true);
        return ((AtomicBoolean) f.get(act)).get();
    }

    private static void collectButtons(View v, List<Button> out) {
        if (v instanceof Button) out.add((Button) v);
        if (v instanceof ViewGroup) {
            for (View c : ((ViewGroup) v).children) collectButtons(c, out);
        }
    }

    private static Button findButton(Activity act, String prefix) {
        List<Button> bs = new ArrayList<>();
        collectButtons(act.contentView, bs);
        for (Button b : bs) {
            String t = String.valueOf(b.getText());
            if (t.startsWith(prefix)) return b;
        }
        throw new RuntimeException("Button not found with prefix: " + prefix);
    }

    private static int countOccurrences(String hay, String needle) {
        int c = 0, i = 0;
        while ((i = hay.indexOf(needle, i)) >= 0) { c++; i += needle.length(); }
        return c;
    }

    private static AlertDialog clickAndAwaitDialog(MainActivity act, String btnPrefix, int timeoutSec) throws Exception {
        int before = AlertDialog.SHOWN.size();
        Button b = findButton(act, btnPrefix);
        if (!b.isEnabled()) throw new RuntimeException("Button not enabled before click: " + btnPrefix);
        b.performClick();
        long deadline = System.currentTimeMillis() + timeoutSec * 1000L;
        while (System.currentTimeMillis() < deadline) {
            if (AlertDialog.SHOWN.size() > before) {
                AlertDialog d = AlertDialog.SHOWN.get(AlertDialog.SHOWN.size() - 1);
                return d;
            }
            Thread.sleep(80);
        }
        throw new RuntimeException("Timed out waiting for dialog after clicking " + btnPrefix + "\nLOG TAIL:\n" + tail(findLogView(act).getText().toString(), 3000));
    }

    private static String tail(String s, int n) {
        return s.length() <= n ? s : s.substring(s.length() - n);
    }

    private static void report(String tag, MainActivity act, AlertDialog d) {
        System.out.println("\n================ RESULT [" + tag + "] ================");
        System.out.println("DIALOG TITLE: " + (d != null ? d.title : "(none)"));
        System.out.println("DIALOG MSG:\n" + (d != null ? d.message : ""));
        String st = SimUsbTransport.simControl("state");
        System.out.println("SIMSTATE " + tag + " " + st);
    }

    private static void reportNoDialog(String tag, MainActivity act) {
        String st = SimUsbTransport.simControl("state");
        System.out.println("SIMSTATE " + tag + " " + st);
    }

    public static void main(String[] args) throws Exception {
        String assetsDir = args[0];
        int port = Integer.parseInt(args[1]);
        System.setProperty("sim.port", String.valueOf(port));
        AssetManager.assetRoot = assetsDir;

        int failures = 0;

        // ---------- Scenario 1: cold OTG attach in MSC mode, no old module ----------
        try {
            SimUsbTransport.simControl("scenario cold_msc");
            SimUsbTransport.permDelayMs = 300;
            MainActivity act = new MainActivity();
            act.onCreate((Bundle) null);
            Button injectBtn = findButton(act, "①");

            int before = AlertDialog.SHOWN.size();
            injectBtn.performClick();
            Thread.sleep(700);
            // Try clicking again mid-job -> AtomicBoolean busy guard must block duplicate run
            findButton(act, "①").performClick();

            long deadline = System.currentTimeMillis() + 120000;
            AlertDialog d = null;
            while (System.currentTimeMillis() < deadline && AlertDialog.SHOWN.size() == before) {
                Thread.sleep(80);
            }
            d = AlertDialog.SHOWN.get(AlertDialog.SHOWN.size() - 1);
            report("S1_COLD_MSC", act, d);
            String logTxt = findLogView(act).getText().toString();
            int banners = countOccurrences(logTxt, "开始：一键注入 SA2");
            System.out.println("CHECK S1 job_banners=" + banners + " (expected 1, re-entrancy guard)");
            act.onDestroy();
            if (d == null || !"✓ 操作成功".equals(d.title.toString()) || !d.message.toString().contains("VERDICT: PASS") || banners != 1) {
                failures++;
            }
        } catch (Throwable t) {
            failures++;
            t.printStackTrace(System.out);
        }

        // ---------- Scenario 2: already in Service Mode with old module live + FL4 kmod loaded ----------
        try {
            SimUsbTransport.simControl("scenario live_old_module");
            SimUsbTransport.permDelayMs = 250;
            MainActivity act = new MainActivity();
            act.onCreate((Bundle) null);
            AlertDialog d = clickAndAwaitDialog(act, "①", 120);
            report("S2_HOT_SWAP", act, d);
            String logTxt = findLogView(act).getText().toString();
            boolean sawUnload = logTxt.contains("自动执行干净卸载后再注入");
            boolean sawKmodReuse = logTxt.contains("a7r3_fl4 已在本次开机 RAM 内常驻");
            System.out.println("CHECK S2 sawUnload=" + sawUnload + " sawKmodReuse=" + sawKmodReuse);
            act.onDestroy();
            if (!"✓ 操作成功".equals(d.title.toString()) || !d.message.toString().contains("VERDICT: PASS") || !sawUnload || !sawKmodReuse) {
                failures++;
            }
        } catch (Throwable t) {
            failures++;
            t.printStackTrace(System.out);
        }

        // ---------- Scenario 3: MTP mode safety rejection ----------
        try {
            SimUsbTransport.simControl("scenario mtp_mode");
            SimUsbTransport.permDelayMs = 100;
            MainActivity act = new MainActivity();
            act.onCreate((Bundle) null);
            AlertDialog d = clickAndAwaitDialog(act, "①", 60);
            report("S3_MTP_REJECT", act, d);
            act.onDestroy();
            if (!"✕ 操作提示".equals(d.title.toString()) || !d.message.toString().contains("MTP/PTP")) {
                failures++;
            }
        } catch (Throwable t) {
            failures++;
            t.printStackTrace(System.out);
        }

        // ---------- Scenario 4: slow USB permission dialog (1.2s) + first insmod failure retry ----------
        try {
            SimUsbTransport.simControl("scenario insmod_retry");
            SimUsbTransport.permDelayMs = 1200;
            MainActivity act = new MainActivity();
            act.onCreate((Bundle) null);
            long t0 = System.currentTimeMillis();
            AlertDialog d = clickAndAwaitDialog(act, "①", 120);
            long elapsed = System.currentTimeMillis() - t0;
            report("S4_INSMOD_RETRY_SLOW_PERM", act, d);
            System.out.println("CHECK S4 elapsed_ms=" + elapsed);
            act.onDestroy();
            if (!"✓ 操作成功".equals(d.title.toString()) || !d.message.toString().contains("VERDICT: PASS")) {
                failures++;
            }
        } catch (Throwable t) {
            failures++;
            t.printStackTrace(System.out);
        }

        // ---------- Scenario 5: without resetting camera state, Unload -> Status -> Re-inject ----------
        try {
            SimUsbTransport.permDelayMs = 200;
            MainActivity act = new MainActivity();
            act.onCreate((Bundle) null);
            AlertDialog d1 = clickAndAwaitDialog(act, "②", 60);
            report("S5A_UNLOAD_BTN", act, d1);

            // Status button has showVerdictDialog=false on success -> wait on busy flag
            Button statusBtn = findButton(act, "查看相机状态");
            statusBtn.performClick();
            Thread.sleep(300);
            long dl = System.currentTimeMillis() + 60000;
            while (System.currentTimeMillis() < dl && readBusy(act)) {
                Thread.sleep(100);
            }
            String stLog = findLogView(act).getText().toString();
            boolean statusOk = stLog.contains("im.elf PID: 213");
            reportNoDialog("S5B_STATUS_BTN", act);
            System.out.println("CHECK S5B statusOk=" + statusOk);

            AlertDialog d3 = clickAndAwaitDialog(act, "①", 120);
            report("S5C_REINJECT_AFTER_UNLOAD", act, d3);
            act.onDestroy();
            if (!d1.message.toString().contains("已卸载当前相机 RAM 中运行的扩展") || !statusOk
                    || !"✓ 操作成功".equals(d3.title.toString()) || !d3.message.toString().contains("VERDICT: PASS")) {
                failures++;
            }
        } catch (Throwable t) {
            failures++;
            t.printStackTrace(System.out);
        }

        System.out.println("\nSIMRUN SUMMARY failures=" + failures);
        SimUsbTransport.simControl("quit");
        System.out.flush();
        System.exit(failures == 0 ? 0 : 1);
    }
}
