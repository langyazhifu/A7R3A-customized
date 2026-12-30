#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Generate minimal PC-JVM test doubles for android.* used by the app's real classes."""
from pathlib import Path

ROOT = Path(__file__).resolve().parent / "jstub"


def w(rel, body):
    p = ROOT / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(body, encoding="utf-8")


w("android/content/Context.java", r'''package android.content;
import java.util.*;
public class Context {
    public static final String USB_SERVICE = "usb";
    public static final String CLIPBOARD_SERVICE = "clipboard";
    public static final int RECEIVER_EXPORTED = 2;
    private static final Map<Context, List<BroadcastReceiver>> RECEIVERS = new HashMap<>();
    private static final Map<Context, IntentFilter> FILTERS = new HashMap<>();
    private final Map<String, Object> services = new HashMap<>();
    public Object getSystemService(String name) {
        if (USB_SERVICE.equals(name)) {
            Object o = services.get(name);
            if (o == null) { o = new android.hardware.usb.UsbManager(); services.put(name, o); }
            return o;
        }
        if (CLIPBOARD_SERVICE.equals(name)) {
            Object o = services.get(name);
            if (o == null) { o = new ClipboardManager(); services.put(name, o); }
            return o;
        }
        return null;
    }
    public String getPackageName() { return "com.a7r3a.sa2injector"; }
    public Intent registerReceiver(BroadcastReceiver r, IntentFilter f) { registerReceiver(r, f, 0); return null; }
    public Intent registerReceiver(BroadcastReceiver r, IntentFilter f, int flags) {
        synchronized (RECEIVERS) { RECEIVERS.computeIfAbsent(this, k -> new ArrayList<>()).add(r); FILTERS.put(this, f); }
        return null;
    }
    public void unregisterReceiver(BroadcastReceiver r) {
        synchronized (RECEIVERS) { List<BroadcastReceiver> l = RECEIVERS.get(this); if (l != null) l.remove(r); }
    }
    public static void deliverBroadcast(Intent intent) {
        List<Context> contexts;
        synchronized (RECEIVERS) { contexts = new ArrayList<>(RECEIVERS.keySet()); }
        for (Context c : contexts) {
            List<BroadcastReceiver> rs;
            IntentFilter f;
            synchronized (RECEIVERS) { rs = new ArrayList<>(RECEIVERS.get(c)); f = FILTERS.get(c); }
            for (BroadcastReceiver r : rs) {
                if (f == null || f.hasAction(intent.getAction())) r.onReceive(c, intent);
            }
        }
    }
}
''')

w("android/content/Intent.java", r'''package android.content;
import java.util.*;
public class Intent {
    private String action;
    private String pkg;
    private final Map<String, Object> extras = new HashMap<>();
    public Intent() {}
    public Intent(String action) { this.action = action; }
    public String getAction() { return action; }
    public void setAction(String a) { this.action = a; }
    public Intent setPackage(String p) { this.pkg = p; return this; }
    public String getPackage() { return pkg; }
    public Intent putExtra(String k, boolean v) { extras.put(k, v); return this; }
    public boolean getBooleanExtra(String k, boolean def) { Object o = extras.get(k); return o instanceof Boolean ? (Boolean) o : def; }
}
''')

w("android/content/IntentFilter.java", r'''package android.content;
import java.util.*;
public class IntentFilter {
    private final Set<String> actions = new HashSet<>();
    public IntentFilter() {}
    public IntentFilter(String action) { actions.add(action); }
    public void addAction(String a) { actions.add(a); }
    public boolean hasAction(String a) { return actions.contains(a); }
}
''')

w("android/content/BroadcastReceiver.java", r'''package android.content;
public abstract class BroadcastReceiver {
    public abstract void onReceive(Context context, Intent intent);
}
''')

w("android/content/ClipData.java", r'''package android.content;
public class ClipData {
    public final CharSequence text;
    public ClipData(CharSequence t) { text = t; }
    public static ClipData newPlainText(CharSequence label, CharSequence text) { return new ClipData(text); }
}
''')

w("android/content/ClipboardManager.java", r'''package android.content;
public class ClipboardManager {
    private ClipData clip;
    public void setPrimaryClip(ClipData c) { clip = c; }
    public ClipData getPrimaryClip() { return clip; }
}
''')

w("android/content/res/Resources.java", r'''package android.content.res;
import android.util.DisplayMetrics;
public class Resources {
    private final DisplayMetrics dm = new DisplayMetrics();
    public DisplayMetrics getDisplayMetrics() { return dm; }
}
''')

w("android/util/DisplayMetrics.java", r'''package android.util;
public class DisplayMetrics { public float density = 2.75f; }
''')

w("android/content/res/AssetManager.java", r'''package android.content.res;
import java.io.*;
import java.nio.file.*;
public class AssetManager {
    public static volatile String assetRoot = "";
    public InputStream open(String name) throws IOException {
        return Files.newInputStream(Paths.get(assetRoot, name));
    }
}
''')

w("android/app/PendingIntent.java", r'''package android.app;
import android.content.*;
public class PendingIntent {
    public static final int FLAG_UPDATE_CURRENT = 0x08000000;
    public static final int FLAG_MUTABLE = 0x02000000;
    public static final int FLAG_IMMUTABLE = 0x04000000;
    private final Intent intent;
    private PendingIntent(Intent i) { intent = i; }
    public static PendingIntent getBroadcast(Context ctx, int req, Intent i, int flags) { return new PendingIntent(i); }
    public Intent getIntent() { return intent; }
}
''')

w("android/app/Activity.java", r'''package android.app;
import android.content.*;
import android.content.res.*;
import android.os.Bundle;
import android.view.*;
public class Activity extends Context {
    public View contentView;
    private Intent intent = new Intent();
    private final Window window = new Window();
    private final Resources resources = new Resources();
    private final AssetManager assets = new AssetManager();
    protected void onCreate(Bundle savedInstanceState) {}
    protected void onNewIntent(Intent intent) {}
    protected void onResume() {}
    protected void onDestroy() {}
    public Window getWindow() { return window; }
    public void setContentView(View v) { contentView = v; }
    public Resources getResources() { return resources; }
    public AssetManager getAssets() { return assets; }
    public Intent getIntent() { return intent; }
    public void setIntent(Intent i) { intent = i; }
}
''')

w("android/app/AlertDialog.java", r'''package android.app;
import android.content.Context;
import java.util.List;
import java.util.concurrent.CopyOnWriteArrayList;
public class AlertDialog {
    public static final List<AlertDialog> SHOWN = new CopyOnWriteArrayList<>();
    public CharSequence title;
    public CharSequence message;
    public boolean shown = false;
    public void show() { shown = true; SHOWN.add(this); }
    public static class Builder {
        private final AlertDialog d = new AlertDialog();
        public Builder(Context c) {}
        public Builder setTitle(CharSequence t) { d.title = t; return this; }
        public Builder setMessage(CharSequence m) { d.message = m; return this; }
        public Builder setPositiveButton(CharSequence t, Object l) { return this; }
        public AlertDialog create() { return d; }
    }
}
''')

w("android/os/Bundle.java", r'''package android.os;
public class Bundle {}
''')

w("android/os/Build.java", r'''package android.os;
public class Build { public static class VERSION { public static final int SDK_INT = 34; } }
''')

w("android/os/Looper.java", r'''package android.os;
public class Looper {
    private static final Looper MAIN = new Looper();
    public static Looper getMainLooper() { return MAIN; }
}
''')

w("android/os/Handler.java", r'''package android.os;
public class Handler {
    public Handler(Looper l) {}
    public boolean post(Runnable r) { r.run(); return true; }
}
''')

w("android/graphics/Color.java", r'''package android.graphics;
public class Color {
    public static final int WHITE = 0xFFFFFFFF;
    public static int parseColor(String hex) { return (int) Long.parseLong(hex.replace("#", ""), 16) | (hex.length() == 7 ? 0xFF000000 : 0); }
}
''')

w("android/graphics/Typeface.java", r'''package android.graphics;
public class Typeface {
    public static final int BOLD = 1;
    public static final Typeface MONOSPACE = new Typeface();
}
''')

w("android/graphics/drawable/GradientDrawable.java", r'''package android.graphics.drawable;
public class GradientDrawable {
    public void setColor(int c) {}
    public void setCornerRadius(float r) {}
}
''')

w("android/view/View.java", r'''package android.view;
public class View {
    public interface OnClickListener { void onClick(View v); }
    public static final int FOCUS_DOWN = 130;
    public OnClickListener listener;
    public boolean enabled = true;
    public ViewGroup.LayoutParams layoutParams;
    public void setOnClickListener(OnClickListener l) { listener = l; }
    public boolean performClick() { if (listener != null) { listener.onClick(this); return true; } return false; }
    public void setBackground(Object o) {}
    public void setBackgroundColor(int c) {}
    public void setPadding(int a, int b, int c, int d) {}
    public void setLayoutParams(ViewGroup.LayoutParams lp) { layoutParams = lp; }
    public void setEnabled(boolean e) { enabled = e; }
    public boolean isEnabled() { return enabled; }
    public void setAlpha(float a) {}
    public boolean post(Runnable r) { r.run(); return true; }
    public boolean fullScroll(int d) { return true; }
}
''')

w("android/view/ViewGroup.java", r'''package android.view;
import java.util.*;
public class ViewGroup extends View {
    public static class LayoutParams {
        public static final int MATCH_PARENT = -1;
        public static final int WRAP_CONTENT = -2;
        public int width, height;
        public LayoutParams(int w, int h) { width = w; height = h; }
    }
    public final List<View> children = new ArrayList<>();
    public void addView(View v) { children.add(v); }
}
''')

w("android/view/Window.java", r'''package android.view;
public class Window {
    public void addFlags(int f) {}
    public void setStatusBarColor(int c) {}
    public void setNavigationBarColor(int c) {}
}
''')

w("android/view/WindowManager.java", r'''package android.view;
public interface WindowManager {
    class LayoutParams { public static final int FLAG_KEEP_SCREEN_ON = 128; }
}
''')

w("android/widget/TextView.java", r'''package android.widget;
import android.view.View;
import android.graphics.Typeface;
public class TextView extends View {
    protected CharSequence text = "";
    public TextView(android.content.Context c) {}
    public void setText(CharSequence t) { text = t; }
    public CharSequence getText() { return text; }
    public void append(CharSequence s) { text = text + s.toString(); }
    public void setTextColor(int c) {}
    public void setTextSize(float s) {}
    public void setAllCaps(boolean b) {}
    public void setTypeface(Typeface t) {}
    public void setTypeface(Typeface t, int style) {}
    public void setMovementMethod(Object m) {}
}
''')

w("android/widget/Button.java", r'''package android.widget;
import android.content.Context;
public class Button extends TextView { public Button(Context c) { super(c); } }
''')

w("android/widget/LinearLayout.java", r'''package android.widget;
import android.content.Context;
import android.view.ViewGroup;
public class LinearLayout extends ViewGroup {
    public static final int HORIZONTAL = 0, VERTICAL = 1;
    public LinearLayout(Context c) {}
    public void setOrientation(int o) {}
    public static class LayoutParams extends ViewGroup.LayoutParams {
        public float weight;
        public LayoutParams(int w, int h) { super(w, h); }
        public LayoutParams(int w, int h, float wt) { super(w, h); weight = wt; }
        public void setMargins(int l, int t, int r, int b) {}
    }
}
''')

w("android/widget/ScrollView.java", r'''package android.widget;
import android.content.Context;
import android.view.ViewGroup;
public class ScrollView extends ViewGroup { public ScrollView(Context c) {} }
''')

w("android/widget/Toast.java", r'''package android.widget;
import android.content.Context;
public class Toast {
    public static final int LENGTH_SHORT = 0;
    public static Toast makeText(Context c, CharSequence s, int d) { return new Toast(); }
    public void show() {}
}
''')

w("android/text/method/ScrollingMovementMethod.java", r'''package android.text.method;
public class ScrollingMovementMethod {}
''')

w("android/hardware/usb/UsbConstants.java", r'''package android.hardware.usb;
public final class UsbConstants {
    public static final int USB_DIR_OUT = 0;
    public static final int USB_DIR_IN = 128;
    public static final int USB_ENDPOINT_XFER_CONTROL = 0;
    public static final int USB_ENDPOINT_XFER_ISO = 1;
    public static final int USB_ENDPOINT_XFER_BULK = 2;
    public static final int USB_ENDPOINT_XFER_INT = 3;
    public static final int USB_CLASS_MASS_STORAGE = 8;
    public static final int USB_CLASS_STILL_IMAGE = 6;
}
''')

w("android/hardware/usb/UsbEndpoint.java", r'''package android.hardware.usb;
public class UsbEndpoint {
    private final int address, type, direction;
    public UsbEndpoint(int address, int type, int direction) { this.address = address; this.type = type; this.direction = direction; }
    public int getAddress() { return address; }
    public int getType() { return type; }
    public int getDirection() { return direction; }
}
''')

w("android/hardware/usb/UsbInterface.java", r'''package android.hardware.usb;
import java.util.*;
public class UsbInterface {
    private final int id, cls;
    private final List<UsbEndpoint> eps;
    public UsbInterface(int id, int cls, List<UsbEndpoint> eps) { this.id = id; this.cls = cls; this.eps = eps; }
    public int getId() { return id; }
    public int getInterfaceClass() { return cls; }
    public int getEndpointCount() { return eps.size(); }
    public UsbEndpoint getEndpoint(int i) { return eps.get(i); }
}
''')

w("android/hardware/usb/UsbDevice.java", r'''package android.hardware.usb;
import java.util.*;
public class UsbDevice {
    private final String name;
    private final int vid, pid;
    private final List<UsbInterface> interfaces;
    public UsbDevice(String name, int vid, int pid, List<UsbInterface> interfaces) {
        this.name = name; this.vid = vid; this.pid = pid; this.interfaces = interfaces;
    }
    public String getDeviceName() { return name; }
    public String getSerialNumber() { return "SIM_SERIAL"; }
    public int getVendorId() { return vid; }
    public int getProductId() { return pid; }
    public String getManufacturerName() { return "Sony"; }
    public String getProductName() { return "ILCE-7RM3A"; }
    public int getInterfaceCount() { return interfaces.size(); }
    public UsbInterface getInterface(int i) { return interfaces.get(i); }
}
''')

w("android/hardware/usb/SimUsbTransport.java", r'''package android.hardware.usb;

import java.io.*;
import java.net.*;
import java.nio.charset.StandardCharsets;
import java.util.*;

/** Binary RPC bridge to the Python camera/OTG simulator process. */
public final class SimUsbTransport {
    private static final SimUsbTransport INST = new SimUsbTransport();
    private Socket socket;
    private DataInputStream in;
    private DataOutputStream out;
    public static volatile long permDelayMs = 350L;

    private SimUsbTransport() {}

    public static SimUsbTransport get() {
        synchronized (INST) {
            if (INST.socket == null) INST.connect();
            return INST;
        }
    }

    private void connect() {
        try {
            int port = Integer.parseInt(System.getProperty("sim.port", "18765"));
            socket = new Socket("127.0.0.1", port);
            socket.setTcpNoDelay(true);
            in = new DataInputStream(new BufferedInputStream(socket.getInputStream()));
            out = new DataOutputStream(new BufferedOutputStream(socket.getOutputStream()));
        } catch (IOException e) { throw new RuntimeException("Sim connect failed", e); }
    }

    private static void putStr(DataOutputStream d, String s) throws IOException {
        byte[] b = s.getBytes(StandardCharsets.UTF_8);
        d.writeShort(b.length); d.write(b);
    }
    private static String getStr(DataInputStream d) throws IOException {
        int n = d.readUnsignedShort();
        byte[] b = new byte[n]; d.readFully(b);
        return new String(b, StandardCharsets.UTF_8);
    }

    public synchronized byte[] call(byte[] body) throws IOException {
        out.writeInt(body.length);
        out.write(body);
        out.flush();
        int len = in.readInt();
        byte[] resp = new byte[len];
        in.readFully(resp);
        return resp;
    }

    private static ByteArrayOutputStream req(int op) {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        b.write(op);
        return b;
    }

    public static List<UsbDevice> enumDevices() {
        try {
            byte[] r = get().call(new byte[]{1});
            DataInputStream d = new DataInputStream(new ByteArrayInputStream(r));
            int cnt = d.readUnsignedShort();
            List<UsbDevice> out = new ArrayList<>();
            for (int i = 0; i < cnt; i++) {
                String name = getStr(d);
                int vid = d.readUnsignedShort(), pid = d.readUnsignedShort();
                int ifc = d.readUnsignedShort();
                List<UsbInterface> ifs = new ArrayList<>();
                for (int j = 0; j < ifc; j++) {
                    int id = d.readUnsignedByte(), cls = d.readUnsignedByte(), nec = d.readUnsignedByte();
                    List<UsbEndpoint> eps = new ArrayList<>();
                    for (int k = 0; k < nec; k++) {
                        int addr = d.readUnsignedByte(), type = d.readUnsignedByte(), dir = d.readUnsignedByte();
                        eps.add(new UsbEndpoint(addr, type, dir));
                    }
                    ifs.add(new UsbInterface(id, cls, eps));
                }
                out.add(new UsbDevice(name, vid, pid, ifs));
            }
            return out;
        } catch (IOException e) { throw new RuntimeException("enumDevices RPC failed", e); }
    }

    public static int openHandle(String name) {
        try {
            ByteArrayOutputStream bb = req(2); DataOutputStream d = new DataOutputStream(bb); putStr(d, name);
            DataInputStream r = new DataInputStream(new ByteArrayInputStream(get().call(bb.toByteArray())));
            return r.readInt();
        } catch (IOException e) { return -1; }
    }

    public static boolean claim(int handle, int ifId) {
        try {
            ByteArrayOutputStream bb = req(3); DataOutputStream d = new DataOutputStream(bb); d.writeInt(handle); d.writeByte(ifId);
            return get().call(bb.toByteArray())[0] == 1;
        } catch (IOException e) { return false; }
    }

    public static void release(int handle, int ifId) {
        try {
            ByteArrayOutputStream bb = req(4); DataOutputStream d = new DataOutputStream(bb); d.writeInt(handle); d.writeByte(ifId);
            get().call(bb.toByteArray());
        } catch (IOException ignored) {}
    }

    public static void closeHandle(int handle) {
        try {
            ByteArrayOutputStream bb = req(5); DataOutputStream d = new DataOutputStream(bb); d.writeInt(handle);
            get().call(bb.toByteArray());
        } catch (IOException ignored) {}
    }

    public static int controlOut(int handle, int rt, int reqNo, int val, int idx, byte[] data, int len, int timeout) {
        try {
            ByteArrayOutputStream bb = req(6); DataOutputStream d = new DataOutputStream(bb);
            d.writeInt(handle); d.writeByte(rt); d.writeByte(reqNo);
            d.writeShort(val); d.writeShort(idx); d.writeShort(len); d.writeInt(timeout);
            if (data != null && len > 0) d.write(data, 0, Math.min(len, data.length));
            DataInputStream r = new DataInputStream(new ByteArrayInputStream(get().call(bb.toByteArray())));
            return r.readInt();
        } catch (IOException e) { return -1; }
    }

    public static int bulkOut(int handle, int epAddr, byte[] buf, int off, int len, int timeout) {
        try {
            ByteArrayOutputStream bb = req(7); DataOutputStream d = new DataOutputStream(bb);
            d.writeInt(handle); d.writeByte(epAddr); d.writeInt(timeout); d.writeInt(len);
            d.write(buf, off, len);
            DataInputStream r = new DataInputStream(new ByteArrayInputStream(get().call(bb.toByteArray())));
            return r.readInt();
        } catch (IOException e) { return -1; }
    }

    public static int bulkIn(int handle, int epAddr, byte[] buf, int off, int len, int timeout) {
        try {
            ByteArrayOutputStream bb = req(8); DataOutputStream d = new DataOutputStream(bb);
            d.writeInt(handle); d.writeByte(epAddr); d.writeInt(len); d.writeInt(timeout);
            byte[] r = get().call(bb.toByteArray());
            DataInputStream dis = new DataInputStream(new ByteArrayInputStream(r));
            int n = dis.readInt();
            if (n > 0) dis.readFully(buf, off, n);
            return n;
        } catch (IOException e) { return -1; }
    }

    public static String simControl(String cmd) {
        try {
            ByteArrayOutputStream bb = req(99); DataOutputStream d = new DataOutputStream(bb); putStr(d, cmd);
            DataInputStream r = new DataInputStream(new ByteArrayInputStream(get().call(bb.toByteArray())));
            return getStr(r);
        } catch (IOException e) { return "ERR:" + e.getMessage(); }
    }
}
''')

w("android/hardware/usb/UsbDeviceConnection.java", r'''package android.hardware.usb;
import java.util.*;
public class UsbDeviceConnection {
    private final UsbDevice device;
    private final int handle;
    private final Set<Integer> claimed = new HashSet<>();
    public UsbDeviceConnection(UsbDevice dev, int handle) { this.device = dev; this.handle = handle; }
    public int controlTransfer(int requestType, int request, int value, int index, byte[] buffer, int length, int timeout) {
        return SimUsbTransport.controlOut(handle, requestType, request, value, index, buffer, length, timeout);
    }
    public int bulkTransfer(UsbEndpoint endpoint, byte[] buffer, int offset, int length, int timeout) {
        if (offset < 0 || length < 0 || offset + length > buffer.length) throw new IllegalArgumentException("bad bulk range");
        if (endpoint.getDirection() == UsbConstants.USB_DIR_IN)
            return SimUsbTransport.bulkIn(handle, endpoint.getAddress(), buffer, offset, length, timeout);
        return SimUsbTransport.bulkOut(handle, endpoint.getAddress(), buffer, offset, length, timeout);
    }
    public boolean claimInterface(UsbInterface intf, boolean force) {
        boolean ok = SimUsbTransport.claim(handle, intf.getId());
        if (ok) claimed.add(intf.getId());
        return ok;
    }
    public boolean releaseInterface(UsbInterface intf) {
        if (!claimed.remove(intf.getId())) return false;
        SimUsbTransport.release(handle, intf.getId());
        return true;
    }
    public boolean resetDevice() { return true; }
    public void close() { SimUsbTransport.closeHandle(handle); }
}
''')

w("android/hardware/usb/UsbManager.java", r'''package android.hardware.usb;
import android.app.PendingIntent;
import android.content.*;
import java.util.*;
import java.util.concurrent.*;
import java.util.concurrent.atomic.AtomicInteger;

public class UsbManager {
    public static final String EXTRA_PERMISSION_GRANTED = "android.hardware.usb.extra.PERMISSION_GRANTED";
    public static final String ACTION_USB_DEVICE_ATTACHED = "android.hardware.usb.action.USB_DEVICE_ATTACHED";
    public static final String ACTION_USB_PERMISSION = "com.android.example.USB_PERMISSION";
    private static final Set<String> GRANTED = ConcurrentHashMap.newKeySet();
    private static final AtomicInteger SREQ = new AtomicInteger();

    public HashMap<String, UsbDevice> getDeviceList() {
        HashMap<String, UsbDevice> m = new HashMap<>();
        for (UsbDevice d : SimUsbTransport.enumDevices()) m.put(d.getDeviceName(), d);
        return m;
    }
    public boolean hasPermission(UsbDevice device) { return GRANTED.contains(device.getDeviceName()); }
    public void requestPermission(final UsbDevice device, final PendingIntent pi) {
        final String name = device.getDeviceName();
        final String action = pi.getIntent() != null && pi.getIntent().getAction() != null
                ? pi.getIntent().getAction() : ACTION_USB_PERMISSION;
        Thread t = new Thread(() -> {
            try { Thread.sleep(SimUsbTransport.permDelayMs); } catch (InterruptedException ignored) {}
            GRANTED.add(name);
            Intent in = new Intent(action);
            in.putExtra(EXTRA_PERMISSION_GRANTED, true);
            Context.deliverBroadcast(in);
        }, "sim-usb-perm-" + SREQ.incrementAndGet());
        t.setDaemon(true);
        t.start();
    }
    public UsbDeviceConnection openDevice(UsbDevice device) {
        int h = SimUsbTransport.openHandle(device.getDeviceName());
        if (h <= 0) return null;
        return new UsbDeviceConnection(device, h);
    }
}
''')

print("Android test stubs written to", ROOT)
