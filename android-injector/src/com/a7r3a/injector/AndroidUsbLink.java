package com.a7r3a.injector;

import android.hardware.usb.UsbConstants;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbEndpoint;
import android.hardware.usb.UsbInterface;
import java.util.ArrayList;
import java.util.List;

/** UsbLink backed by Android UsbDeviceConnection on a claimed interface. */
public final class AndroidUsbLink implements UsbLink {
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
        UsbEndpoint ep = outEps.get(epIndex);
        int n = conn.bulkTransfer(ep, data, offset, length, timeoutMs);
        if (n < 0) throw new UsbException("bulk OUT stall/timeout on ep 0x" + Integer.toHexString(ep.getAddress()));
        return n;
    }

    @Override
    public int bulkIn(int epIndex, byte[] buffer, int offset, int length, int timeoutMs) {
        if (epIndex < 0 || epIndex >= inEps.size()) return -1;
        UsbEndpoint ep = inEps.get(epIndex);
        return conn.bulkTransfer(ep, buffer, offset, length, timeoutMs);
    }

    @Override
    public void clearHalt(int epIndex, boolean isIn) {
        List<UsbEndpoint> list = isIn ? inEps : outEps;
        if (epIndex < 0 || epIndex >= list.size()) return;
        UsbEndpoint ep = list.get(epIndex);
        // Standard USB CLEAR_FEATURE(ENDPOINT_HALT): bmRequestType 0x02, bRequest 0
        conn.controlTransfer(0x02, 0x00, 0, ep.getAddress(), null, 0, 1000);
    }

    @Override
    public void close() {
        try { conn.releaseInterface(intf); } catch (Exception ignored) {}
        try { conn.close(); } catch (Exception ignored) {}
    }
}
