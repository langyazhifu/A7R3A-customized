package com.a7r3a.sa2injector;

/** Minimal USB link abstraction (implemented by Android UsbDeviceConnection or PC mocks). */
public interface UsbLink {
    int getPid();

    /** Vendor/class control transfer OUT. Returns bytes transferred or throws UsbException. */
    int controlOut(int requestType, int request, int value, int index, byte[] data, int length, int timeoutMs) throws UsbException;

    /** Bulk OUT on bulk-out endpoint index (0-based in descriptor order). Returns bytes written. */
    int bulkOut(int epIndex, byte[] data, int offset, int length, int timeoutMs) throws UsbException;

    /** Bulk IN on bulk-in endpoint index (0-based in descriptor order). Returns bytes read. */
    int bulkIn(int epIndex, byte[] buffer, int offset, int length, int timeoutMs) throws UsbException;

    void clearHalt(int epIndexInOrOut, boolean isIn) throws UsbException;

    void close();

    class UsbException extends Exception {
        public UsbException(String msg) { super(msg); }
        public UsbException(String msg, Throwable cause) { super(msg, cause); }
    }
}
