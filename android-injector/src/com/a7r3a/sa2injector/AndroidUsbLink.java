package com.a7r3a.sa2injector;

import android.hardware.usb.UsbConstants;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbEndpoint;
import android.hardware.usb.UsbInterface;
import java.util.ArrayList;
import java.util.List;

/** UsbLink backed by Android UsbDeviceConnection on a claimed interface. */
public final class AndroidUsbLink implements UsbLink {
    /**
     * Android's UsbDeviceConnection.bulkTransfer maps 1:1 to a single USBDEVFS_BULK URB on
     * most kernels and does NOT split oversized transfers. Large writes (e.g. the 641 KB
     * addon .so) can fail with -ENOMEM / -ETIMEDOUT and leave a half-written packet, which
     * later surfaces as "Wrong senser sequence". Cap every raw transfer at 16 KB; the
     * Senser layer above already splits logical packets into 32 KB chunks with retries.
     */
    private static final int MAX_USB_TRANSFER = 16384;

    private final UsbDeviceConnection conn;
    private final UsbInterface intf;
    private final List<UsbEndpoint> inEps = new ArrayList<>();
    private final List<UsbEndpoint> outEps = new ArrayList<>();
    private final int pid;

    public AndroidUsbLink(UsbDeviceConnection conn, UsbInterface intf, int pid) {
        this.conn = conn;
        this.intf = intf;
        this.pid = pid;
        for (int i = 0; i < intf.getEndpointCount(); i++) {
            UsbEndpoint ep = intf.getEndpoint(i);
            if (ep.getType() == UsbConstants.USB_ENDPOINT_XFER_BULK) {
                if (ep.getDirection() == UsbConstants.USB_DIR_IN) inEps.add(ep);
                else outEps.add(ep);
            }
        }
    }

    public UsbInterface getInterface() { return intf; }

    public int bulkInCount() { return inEps.size(); }
    public int bulkOutCount() { return outEps.size(); }

    @Override
    public int getPid() { return pid; }

    @Override
    public int controlOut(int requestType, int request, int value, int index, byte[] data, int length, int timeoutMs) throws UsbException {
        byte[] buf = data != null ? data : new byte[Math.max(0, length)];
        int n = conn.controlTransfer(requestType, request, value, index, buf, length, timeoutMs);
        if (n < 0) throw new UsbException("controlTransfer OUT failed (" + n + ")");
        return n;
    }

    @Override
    public int bulkOut(int epIndex, byte[] data, int offset, int length, int timeoutMs) throws UsbException {
        if (epIndex < 0 || epIndex >= outEps.size()) throw new UsbException("Invalid bulk OUT ep index " + epIndex + " (have " + outEps.size() + ")");
        if (length <= 0) return 0;
        UsbEndpoint ep = outEps.get(epIndex);
        int cap = Math.min(length, MAX_USB_TRANSFER);
        int n = conn.bulkTransfer(ep, data, offset, cap, timeoutMs);
        if (n < 0) {
            // Clear a possible STALL/halt so the retry in InjectorCore can recover the pipe.
            try { clearHalt(epIndex, false); } catch (Exception ignored) {}
            throw new UsbException("bulk OUT stall/timeout (" + n + ") on ep 0x" + Integer.toHexString(ep.getAddress())
                    + " len=" + cap);
        }
        return n;
    }

    @Override
    public int bulkIn(int epIndex, byte[] buffer, int offset, int length, int timeoutMs) {
        if (epIndex < 0 || epIndex >= inEps.size()) return -1;
        if (length <= 0) return 0;
        UsbEndpoint ep = inEps.get(epIndex);
        // Do NOT force-read the full length: a short read is a valid USB packet boundary.
        return conn.bulkTransfer(ep, buffer, offset, Math.min(length, MAX_USB_TRANSFER), timeoutMs);
    }

    @Override
    public void clearHalt(int epIndex, boolean isIn) {
        List<UsbEndpoint> list = isIn ? inEps : outEps;
        if (epIndex < 0 || epIndex >= list.size()) return;
        UsbEndpoint ep = list.get(epIndex);
        // Standard USB CLEAR_FEATURE(ENDPOINT_HALT): bmRequestType 0x02, bRequest 0
        try {
            conn.controlTransfer(0x02, 0x00, 0, ep.getAddress(), null, 0, 1000);
        } catch (Exception ignored) {}
    }

    /**
     * Android's public UsbDeviceConnection API has no USB bus reset, so clear STALL on
     * every bulk endpoint; UsbBridge then closes/reopens the device connection.
     */
    public void recoverEndpoints() {
        for (int i = 0; i < inEps.size(); i++) clearHalt(i, true);
        for (int i = 0; i < outEps.size(); i++) clearHalt(i, false);
    }

    @Override
    public void close() {
        try { conn.releaseInterface(intf); } catch (Exception ignored) {}
        try { conn.close(); } catch (Exception ignored) {}
    }
}
