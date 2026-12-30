package com.a7r3a.sa2injector;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.hardware.usb.UsbConstants;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbInterface;
import android.hardware.usb.UsbManager;
import android.os.Build;
import java.util.HashMap;
import java.util.Map;

/** Handles Android USB permissions, interface claiming and Sony MSC->Service Mode switching. */
public final class UsbBridge {
    private static final String ACTION_USB_PERMISSION = "com.a7r3a.sa2injector.USB_PERMISSION";
    private static final int SONY_VID = 0x054c;

    private final Activity activity;
    private final UsbManager usbManager;
    private final Object permLock = new Object();
    private volatile boolean permResult = false;
    private volatile boolean permReceived = false;
    private final BroadcastReceiver permReceiver;
    private boolean receiverRegistered = false;

    public UsbBridge(Activity activity) {
        this.activity = activity;
        this.usbManager = (UsbManager) activity.getSystemService(Context.USB_SERVICE);
        this.permReceiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context context, Intent intent) {
                if (ACTION_USB_PERMISSION.equals(intent.getAction())) {
                    synchronized (permLock) {
                        permResult = intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false);
                        permReceived = true;
                        permLock.notifyAll();
                    }
                }
            }
        };
        IntentFilter filter = new IntentFilter(ACTION_USB_PERMISSION);
        if (Build.VERSION.SDK_INT >= 33) {
            activity.registerReceiver(permReceiver, filter, Context.RECEIVER_EXPORTED);
        } else {
            activity.registerReceiver(permReceiver, filter);
        }
        receiverRegistered = true;
    }

    public void close() {
        if (receiverRegistered) {
            try { activity.unregisterReceiver(permReceiver); } catch (Exception ignored) {}
            receiverRegistered = false;
        }
    }

    public UsbDevice findSonyDevice() {
        HashMap<String, UsbDevice> map = usbManager.getDeviceList();
        for (UsbDevice d : map.values()) {
            if (d.getVendorId() == SONY_VID) return d;
        }
        return null;
    }

    public String describeDevices() {
        StringBuilder sb = new StringBuilder();
        for (UsbDevice d : usbManager.getDeviceList().values()) {
            sb.append(String.format("VID=%04X PID=%04X (%s/%s)\n",
                    d.getVendorId(), d.getProductId(),
                    d.getManufacturerName() != null ? d.getManufacturerName() : "?",
                    d.getProductName() != null ? d.getProductName() : "?"));
            for (int i = 0; i < d.getInterfaceCount(); i++) {
                UsbInterface itf = d.getInterface(i);
                sb.append(String.format("  if%d class=0x%02x endpoints=%d\n",
                        itf.getId(), itf.getInterfaceClass(), itf.getEndpointCount()));
            }
        }
        return sb.length() == 0 ? "(未检测到任何 USB 设备)" : sb.toString();
    }

    public boolean ensurePermission(UsbDevice dev, InjectorCore.Logger log) throws Exception {
        if (usbManager.hasPermission(dev)) return true;
        log.log("[*] 请求手机 USB 访问权限（PID " + String.format("%04X", dev.getProductId()) + "），请在弹窗点击「允许」...");
        synchronized (permLock) {
            permReceived = false;
            permResult = false;
            int flags = PendingIntent.FLAG_UPDATE_CURRENT;
            if (Build.VERSION.SDK_INT >= 31) flags |= PendingIntent.FLAG_MUTABLE;
            Intent intent = new Intent(ACTION_USB_PERMISSION);
            intent.setPackage(activity.getPackageName());
            PendingIntent pi = PendingIntent.getBroadcast(activity, 0, intent, flags);
            usbManager.requestPermission(dev, pi);

            long deadline = System.currentTimeMillis() + 45000;
            while (!permReceived && System.currentTimeMillis() < deadline) {
                try { permLock.wait(1000); } catch (InterruptedException e) { Thread.currentThread().interrupt(); break; }
            }
        }
        boolean ok = permResult && usbManager.hasPermission(dev);
        if (!ok) throw new RuntimeException("未获得相机 USB 访问权限。请允许系统 USB 权限弹窗后重试。");
        log.log("[OK] USB 权限已授予");
        return true;
    }

    private static UsbInterface pickInterface(UsbDevice dev, boolean senserMode) {
        UsbInterface fallback = dev.getInterface(0);
        if (senserMode) {
            for (int i = 0; i < dev.getInterfaceCount(); i++) {
                UsbInterface itf = dev.getInterface(i);
                if (itf.getInterfaceClass() == 255 && countBulk(itf, UsbConstants.USB_DIR_IN) >= 2 && countBulk(itf, UsbConstants.USB_DIR_OUT) >= 2) {
                    return itf;
                }
            }
            for (int i = 0; i < dev.getInterfaceCount(); i++) {
                UsbInterface itf = dev.getInterface(i);
                if (countBulk(itf, UsbConstants.USB_DIR_IN) >= 2 && countBulk(itf, UsbConstants.USB_DIR_OUT) >= 2) return itf;
            }
        } else {
            for (int i = 0; i < dev.getInterfaceCount(); i++) {
                UsbInterface itf = dev.getInterface(i);
                if (itf.getInterfaceClass() == UsbConstants.USB_CLASS_MASS_STORAGE && countBulk(itf, UsbConstants.USB_DIR_IN) >= 1 && countBulk(itf, UsbConstants.USB_DIR_OUT) >= 1) {
                    return itf;
                }
            }
        }
        return fallback;
    }

    private static int countBulk(UsbInterface itf, int dir) {
        int n = 0;
        for (int i = 0; i < itf.getEndpointCount(); i++) {
            android.hardware.usb.UsbEndpoint ep = itf.getEndpoint(i);
            if (ep.getType() == UsbConstants.USB_ENDPOINT_XFER_BULK && ep.getDirection() == dir) n++;
        }
        return n;
    }

    public AndroidUsbLink openAndClaim(UsbDevice dev, boolean senserMode, InjectorCore.Logger log) throws Exception {
        ensurePermission(dev, log);
        UsbDeviceConnection conn = usbManager.openDevice(dev);
        if (conn == null) throw new RuntimeException("openDevice 返回 null（设备可能被占用或刚断开）");
        try {
            UsbInterface itf = pickInterface(dev, senserMode);
            if (itf.getInterfaceClass() == UsbConstants.USB_CLASS_STILL_IMAGE && !senserMode) {
                throw new RuntimeException("相机当前处于 MTP/PTP 模式，请在相机 MENU → 设置 → USB连接 中改为「大容量存储 (Mass Storage)」");
            }
            boolean claimed = conn.claimInterface(itf, true);
            if (!claimed) {
                Thread.sleep(200);
                claimed = conn.claimInterface(itf, true);
            }
            if (!claimed) throw new RuntimeException("claimInterface 失败：USB 接口被其它应用占用");
            AndroidUsbLink link = new AndroidUsbLink(conn, itf, dev.getProductId());
            if (senserMode && (link.bulkInCount() < 2 || link.bulkOutCount() < 2)) {
                throw new RuntimeException("Service Mode 接口批量端点不足: IN=" + link.bulkInCount() + " OUT=" + link.bulkOutCount());
            }
            if (link.bulkInCount() < 1 || link.bulkOutCount() < 1) {
                throw new RuntimeException("接口没有可用的批量端点 (class=0x" + Integer.toHexString(itf.getInterfaceClass()) + ")");
            }
            return link;
        } catch (Exception e) {
            try { conn.close(); } catch (Exception ignored) {}
            throw e;
        }
    }

    private static boolean isSenserPid(int pid) {
        return pid == InjectorCore.PID_SENSER_1 || pid == InjectorCore.PID_SENSER_2;
    }

    /** Find a Sony USB device and establish a raw Senser link (switching MSC to Service Mode if needed). */
    public AndroidUsbLink connectSenserRaw(InjectorCore.Logger log) throws Exception {
        // Permission dialogs (including the second one after MSC->Service Mode re-enumeration)
        // can take up to 45s each; 60s overall used to abort mid-handshake.
        long deadline = System.currentTimeMillis() + 180000;
        int attempt = 0;
        Exception lastError = null;
        while (System.currentTimeMillis() < deadline) {
            attempt++;
            UsbDevice dev = findSonyDevice();
            if (dev == null) {
                log.log("[*] 等待检测到索尼相机 USB（VID 054C）... 请确认 OTG 已连接、相机已开机（" + attempt + "）");
                Thread.sleep(1000);
                continue;
            }
            try {
                if (isSenserPid(dev.getProductId())) {
                    log.log(String.format("[*] 相机已处于 Service Mode (PID %04X)，直接打开...", dev.getProductId()));
                    return openAndClaim(dev, true, log);
                }

                // Assume MSC mode: open bulk endpoints and run Senser auth on raw bulk 0
                log.log(String.format("[*] 相机当前 USB PID=%04X，尝试以 MSC 大容量模式发起 Senser 切换认证...", dev.getProductId()));
                AndroidUsbLink mscLink = null;
                try {
                    mscLink = openAndClaim(dev, false, log);
                    InjectorCore.senserAuthenticate(mscLink, log);
                } finally {
                    if (mscLink != null) mscLink.close();
                }
                log.log("[OK] MSC 侧认证完成，等待相机切换到 Service Mode (PID 0336)...");

                long swDeadline = System.currentTimeMillis() + 30000;
                while (System.currentTimeMillis() < swDeadline) {
                    Thread.sleep(500);
                    UsbDevice d2 = findSonyDevice();
                    if (d2 != null && isSenserPid(d2.getProductId())) {
                        AndroidUsbLink senserLink = openAndClaim(d2, true, log);
                        log.log(String.format("[OK] Service Mode 设备已连接并占用接口 (PID %04X)", d2.getProductId()));
                        return senserLink;
                    }
                }
                throw new RuntimeException("等待 Service Mode (PID 0336) 超时 30 秒");
            } catch (Exception e) {
                lastError = e;
                String m = e.getMessage() != null ? e.getMessage() : e.toString();
                if (m.contains("MTP/PTP") || m.contains("未获得相机 USB 访问权限")) throw e;
                log.log("[!] 连接尝试 #" + attempt + " 未完成: " + m);
                try { Thread.sleep(1500); } catch (InterruptedException ignored) {}
            }
        }
        throw new RuntimeException("无法连接相机 Service 终端: " + (lastError != null ? lastError.getMessage() : "超时"));
    }

    /** Establish Senser session with terminal enabled and verified shell round-trip. */
    public InjectorCore.SenserSession openTerminalSession(InjectorCore.Logger log) throws Exception {
        Exception last = null;
        for (int round = 1; round <= 2; round++) {
            AndroidUsbLink link = null;
            try {
                link = connectSenserRaw(log);
                InjectorCore.SenserSession s = new InjectorCore.SenserSession(link);
                boolean alive = false;
                for (int attempt = 1; attempt <= 3; attempt++) {
                    s.setTerminalReadyDrain();
                    try {
                        String ping = s.shell.run("echo SA2PING", 2);
                        if (ping.contains("SA2PING")) { alive = true; break; }
                    } catch (Exception ignored) {}
                    log.log("[*] 终端未激活，执行二次认证并开启 Service 终端 ("
                            + attempt + "/3)...");
                    InjectorCore.senserAuthenticate(link, log);
                    s.setTerminalEnable(true);
                    Thread.sleep(500);
                }
                if (!alive) throw new RuntimeException("Service 终端激活失败（3 次认证握手均未响应）");
                log.log("[OK] Service 终端已在活动状态");

                String check = s.shell.run("echo SA2TERM_OK", 5);
                if (!check.contains("SA2TERM_OK")) {
                    throw new RuntimeException("Service 终端响应校验失败: " + check.trim());
                }
                log.log("[OK] 相机 BusyBox 终端命令通道验证通过");
                return s;
            } catch (Exception e) {
                String m = e.getMessage() != null ? e.getMessage() : e.toString();
                if (m.contains("MTP/PTP") || m.contains("未获得相机 USB 访问权限")) throw e;
                last = e;
                log.log("[!] USB 会话第 " + round + "/2 轮失败: " + m);
                if (link != null) {
                    link.recoverEndpoints();
                    log.log("[*] 已清除 USB 端点 STALL 并重新打开连接，准备重试...");
                    link.close();
                }
                if (round < 2) Thread.sleep(1200);
            }
        }
        throw last;
    }
}
