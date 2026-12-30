package com.a7r3a.sa2injector;

import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.util.Arrays;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Pure-Java port of host/deploy_ram.py + host/r3a_inject.py (Senser file/terminal channel,
 * shell_command, upload_tmpbt, kmod insmod, remote ptrace dlopen, clean unload).
 * Zero Android imports: runs on both Android runtime and PC JVM unit tests.
 */
public final class InjectorCore {
    public static final int SONY_VID = 0x054c;
    public static final int PID_MSC = 0x0d99;
    public static final int PID_SENSER_1 = 0x0336;
    public static final int PID_SENSER_2 = 0x02a9;

    private static final int SENSER_PFUNC_PRODUCT_INFO = 0x10;
    private static final int SENSER_PFUNC_ADJUST_CONTROL = 0x40;
    private static final int SENSER_PFUNC_FILE_CONTROL = 0xff01;
    private static final int SENSER_MAX_SIZE = 0x100000;
    private static final int SENSER_CHUNK_SIZE = 0x8000;
    /** 32 KB logical Senser write chunks, matching host/vendor/pmca/usb/sony.py SenserWriteChunk. */
    private static final int SENSER_WRITE_CHUNK = 0x8000;
    /** ILCE-7RM3A fw 1.00 build string; refuse to inject into any other model/firmware. */
    public static final String EXPECTED_FW_BUILD = "37161_01.2021032401";

    public interface Logger {
        void log(String msg);
    }

    public static final class PFuncResult {
        public final int response;
        public final byte[] data;
        PFuncResult(int response, byte[] data) { this.response = response; this.data = data; }
    }

    private static final SecureRandom RANDOM = new SecureRandom();

    private InjectorCore() {}

    // -------------------- low-level helpers --------------------

    private static void putU16LE(byte[] b, int o, int v) {
        b[o] = (byte) (v & 0xff);
        b[o + 1] = (byte) ((v >>> 8) & 0xff);
    }

    private static void putU32LE(byte[] b, int o, long v) {
        b[o] = (byte) (v & 0xff);
        b[o + 1] = (byte) ((v >>> 8) & 0xff);
        b[o + 2] = (byte) ((v >>> 16) & 0xff);
        b[o + 3] = (byte) ((v >>> 24) & 0xff);
    }

    private static long getU32LE(byte[] b, int o) {
        return (b[o] & 0xffL) | ((b[o + 1] & 0xffL) << 8) | ((b[o + 2] & 0xffL) << 16) | ((b[o + 3] & 0xffL) << 24);
    }

    private static int getU16BE(byte[] b, int o) {
        return ((b[o] & 0xff) << 8) | (b[o + 1] & 0xff);
    }

    private static void writeAll(UsbLink link, int epIdx, byte[] data, int off, int len, int timeoutMs) throws Exception {
        int done = 0;
        while (done < len) {
            int n = link.bulkOut(epIdx, data, off + done, len - done, timeoutMs);
            if (n <= 0) throw new UsbLink.UsbException("USB bulk OUT returned " + n + " bytes");
            done += n;
        }
    }

    /**
     * Split a Senser logical packet into 32 KB chunks and retry each chunk independently.
     * Android's bulkTransfer does not auto-split large URBs; a single 641 KB write commonly
     * fails with -ENOMEM/-ETIMEDOUT and desynchronizes the Senser sequence number.
     */
    private static void writeSenserChunked(UsbLink link, byte[] data, int timeoutMs) throws Exception {
        for (int off = 0; off < data.length; off += SENSER_WRITE_CHUNK) {
            int len = Math.min(SENSER_WRITE_CHUNK, data.length - off);
            Exception last = null;
            for (int attempt = 0; attempt < 4; attempt++) {
                try {
                    writeAll(link, 0, data, off, len, timeoutMs);
                    last = null;
                    break;
                } catch (Exception e) {
                    last = e;
                    try { link.clearHalt(0, false); } catch (Exception ignored) {}
                    Thread.sleep(300);
                }
            }
            if (last != null) {
                throw new UsbLink.UsbException("Senser 32KB 块写入失败 (offset=" + off + "/" + data.length
                        + ", len=" + len + "): " + last.getMessage(), last);
            }
        }
    }

    private static byte[] readAll(UsbLink link, int epIdx, int len, int timeoutMs) throws Exception {
        byte[] out = new byte[len];
        int got = 0;
        while (got < len) {
            int n = link.bulkIn(epIdx, out, got, len - got, timeoutMs);
            if (n <= 0) throw new UsbLink.UsbException("USB bulk IN timeout at " + got + "/" + len + " bytes");
            got += n;
        }
        return out;
    }

    public static String md5Hex(byte[] data) throws Exception {
        byte[] d = MessageDigest.getInstance("MD5").digest(data);
        StringBuilder sb = new StringBuilder(32);
        for (byte x : d) sb.append(String.format("%02x", x & 0xff));
        return sb.toString();
    }

    // -------------------- Senser authentication --------------------

    /** SonySenserAuthDevice.start() + authenticate() on a raw bulk-capable UsbLink. */
    public static void senserAuthenticate(UsbLink link, Logger log) throws Exception {
        try {
            link.controlOut(0x43, 1, 0x37ff, 0xd7aa, null, 0, 5000);
        } catch (Exception ignored) {
            // StartSenser vendor request may return STALL; upstream ignores it too.
        }
        authenticateLoop(link);
        log.log("[OK] Senser 认证握手通过");
    }

    private static void authenticateLoop(UsbLink link) throws Exception {
        for (int i = 0; i < 3; i++) {
            PFuncResult r1 = sendAuthPacket(link, 1, new byte[0]);
            if (r1.response != 2 && r1.response != 8) {
                throw new RuntimeException("Senser 认证阶段 1 返回异常 ret=" + r1.response);
            }
            byte[] in;
            if (link.getPid() == PID_SENSER_1) {
                byte[] key = (r1.response == 2) ? SenserKeys.sha1Key(i) : SenserKeys.sha256Key(i);
                in = new byte[r1.data.length + key.length];
                System.arraycopy(r1.data, 0, in, 0, r1.data.length);
                System.arraycopy(key, 0, in, r1.data.length, key.length);
            } else {
                in = Arrays.copyOf(r1.data, 4);
            }
            byte[] hash = (r1.response == 2)
                    ? Sha1Faulty.sha1Faulty(in)
                    : MessageDigest.getInstance("SHA-256").digest(in);
            byte[] sendData = new byte[1 + hash.length];
            sendData[0] = 1;
            System.arraycopy(hash, 0, sendData, 1, hash.length);
            PFuncResult r3 = sendAuthPacket(link, 3, sendData);
            if (r3.response != 4) {
                throw new RuntimeException("Senser 认证阶段 3 返回异常 ret=" + r3.response);
            }
        }
        PFuncResult r5 = sendAuthPacket(link, 5, new byte[0]);
        if (r5.response != 6 || (r5.data[0] & 0xff) != 1) {
            throw new RuntimeException("Senser 认证最终校验失败 ret=" + r5.response);
        }
    }

    private static PFuncResult sendAuthPacket(UsbLink link, int cmd, byte[] data) throws Exception {
        byte[] pkt = new byte[516];
        pkt[0] = (byte) (((~cmd) & 0xffff) >>> 8);
        pkt[1] = (byte) ((~cmd) & 0xff);
        pkt[2] = 0; pkt[3] = 0;
        int copy = Math.min(512, data.length);
        System.arraycopy(data, 0, pkt, 4, copy);
        writeAll(link, 0, pkt, 0, 516, 5000);
        byte[] resp = readAll(link, 0, 516, 8000);
        int rcmd = getU16BE(resp, 0);
        int salt = getU16BE(resp, 2);
        int ret = ((~rcmd) & 0xffff) - salt;
        return new PFuncResult(ret, Arrays.copyOfRange(resp, 4, 516));
    }

    // -------------------- Senser session & terminal shell --------------------

    public static final class SenserSession {
        private final UsbLink link;
        private int sequence = 1;
        public final Shell shell;

        public SenserSession(UsbLink link) {
            this.link = link;
            this.shell = new Shell(this);
        }

        public void close() { link.close(); }

        /** SonySenserCamera.setTerminalEnable(enable) */
        public void setTerminalEnable(boolean enable) throws Exception {
            // ProductInfo (0, 0x00f1), data [1/0]; expects response == 1
            byte[] body1 = new byte[5];
            putU16LE(body1, 0, 0);
            putU16LE(body1, 2, 0x00f1);
            body1[4] = (byte) (enable ? 1 : 0);
            PFuncResult r1 = sendPacket(SENSER_PFUNC_PRODUCT_INFO, body1, 15000);
            if (r1.response != 1) throw new RuntimeException("Senser product info (TERM_CHANGE) error " + r1.response);

            // AdjustControl (0x601, 0x1f), data [2/0]; upstream ignores failure
            try {
                byte[] body2 = new byte[5];
                putU16LE(body2, 0, 0x601);
                putU16LE(body2, 2, 0x1f);
                body2[4] = (byte) (enable ? 2 : 0);
                sendPacket(SENSER_PFUNC_ADJUST_CONTROL, body2, 15000);
            } catch (Exception ignored) {}
        }

        public byte[] readTerminal() {
            byte[] buf = new byte[0x40];
            try {
                int n = link.bulkIn(1, buf, 0, 0x40, 100);
                return n > 0 ? Arrays.copyOf(buf, n) : new byte[0];
            } catch (Exception e) {
                return new byte[0];
            }
        }

        public void writeTerminal(byte[] data) throws Exception {
            int off = 0;
            while (off < data.length) {
                int l = Math.min(0x40, data.length - off);
                writeAll(link, 1, data, off, l, 5000);
                off += l;
            }
        }

        public void writeTerminalChunked(byte[] payload) throws Exception {
            final int step = 48;
            for (int off = 0; off < payload.length; off += step) {
                int len = Math.min(step, payload.length - off);
                byte[] part = Arrays.copyOfRange(payload, off, off + len);
                writeTerminal(part);
                if (off + len < payload.length) Thread.sleep(2);
            }
        }

        public PFuncResult sendPacket(int pFunc, byte[] data, int timeoutMs) throws Exception {
            int off = 0;
            while (off < data.length) {
                int remaining = data.length - off;
                int chunk = Math.min(remaining, SENSER_MAX_SIZE);
                byte[] hdr = new byte[12];
                putU32LE(hdr, 0, remaining); // upstream header.size = len(remaining data)
                putU16LE(hdr, 4, pFunc);
                putU16LE(hdr, 6, sequence);
                byte[] outBuf = new byte[12 + chunk];
                System.arraycopy(hdr, 0, outBuf, 0, 12);
                System.arraycopy(data, off, outBuf, 12, chunk);
                writeSenserChunked(link, outBuf, timeoutMs);
                off += chunk;
            }

            ByteArrayOutputStream out = new ByteArrayOutputStream();
            int minSize = (link.getPid() == PID_SENSER_1) ? 0 : 0x200;
            long lastHeaderSize = 0;
            int responseByte = 0;
            while (true) {
                int l = Math.max(minSize - 12, 0);
                byte[] d = readSome(0, 12 + l, timeoutMs);
                long headerSize = getU32LE(d, 0);
                int seq = (d[6] & 0xff) | ((d[7] & 0xff) << 8);
                responseByte = d[11] & 0xff;
                if (seq != sequence) throw new RuntimeException("Wrong senser sequence: got " + seq + " expected " + sequence);
                out.write(d, 12, d.length - 12);
                lastHeaderSize = headerSize;
                int done = Math.max(l, d.length - 12);

                long dataLen = Math.min(headerSize, SENSER_MAX_SIZE);
                int chunkLen = SENSER_CHUNK_SIZE - minSize;
                while (done < dataLen) {
                    int rl = (int) Math.min(dataLen - done, chunkLen);
                    byte[] part = readAll(link, 0, rl, timeoutMs);
                    out.write(part, 0, part.length);
                    done += rl;
                    if (minSize != 0 && (rl & (minSize - 1)) == 0) {
                        readAll(link, 0, minSize, timeoutMs);
                    }
                    chunkLen = SENSER_CHUNK_SIZE;
                }
                if (headerSize <= SENSER_MAX_SIZE) break;
            }
            sequence = (sequence + 1) & 0xffff;
            return new PFuncResult(responseByte, out.toByteArray());
        }

        private byte[] readSome(int epIdx, int len, int timeoutMs) throws Exception {
            byte[] buf = new byte[len];
            int got = 0;
            while (got < 12) {
                int n = link.bulkIn(epIdx, buf, got, len - got, timeoutMs);
                if (n <= 0) throw new UsbLink.UsbException("Senser response header short: " + got + " bytes");
                got += n;
            }
            return Arrays.copyOf(buf, got);
        }

        /** SonySenserCamera.writeFile via pFunc 0xff01 */
        public void senserWriteFile(String filename, byte[] data) throws Exception {
            byte[] nameRaw = filename.getBytes(StandardCharsets.ISO_8859_1);
            int pad = 4 - (nameRaw.length % 4);
            int nameSize = nameRaw.length + pad;
            byte[] body = new byte[4 + nameSize + data.length];
            putU16LE(body, 0, 1); // SONY_FILE_CONTROL_WRITE
            putU16LE(body, 2, nameSize);
            System.arraycopy(nameRaw, 0, body, 4, nameRaw.length);
            System.arraycopy(data, 0, body, 4 + nameSize, data.length);
            PFuncResult r = sendPacket(SENSER_PFUNC_FILE_CONTROL, body, 60000);
            if (r.response != 1) throw new RuntimeException("Senser 文件写入错误 (code " + r.response + ") path=" + filename);
        }

        public void setTerminalReadyDrain() throws Exception {
            for (int i = 0; i < 5; i++) {
                readTerminal();
                Thread.sleep(50);
            }
        }
    }

    public static final class Shell {
        private final SenserSession s;
        Shell(SenserSession s) { this.s = s; }

        public String run(String cmd) throws Exception { return run(cmd, 15); }

        public String run(String cmd, int timeoutSec) throws Exception {
            if (cmd.indexOf('\0') >= 0) throw new IllegalArgumentException("NUL in command");
            String clean = cmd.trim().replaceAll(";+$", "");
            if (clean.isEmpty()) return "";

            byte[] tokBytes = new byte[6];
            RANDOM.nextBytes(tokBytes);
            StringBuilder sb = new StringBuilder(12);
            for (byte b : tokBytes) sb.append(String.format("%02x", b & 0xff));
            String tok = sb.toString();
            String startTag = "__A7B_" + tok + "__";
            String endTag = "__A7E_" + tok + "__";

            String bCmd = "echo \"" + startTag.substring(0, 6) + "\"\"" + startTag.substring(6) + "\"";
            String eCmd = "echo \"" + endTag.substring(0, 6) + "\"\"" + endTag.substring(6) + "\"";
            String sep = clean.indexOf('\n') >= 0 ? "\n" : "; ";
            String wire = bCmd + sep + clean + sep + eCmd + "\n";
            s.writeTerminalChunked(wire.getBytes(StandardCharsets.UTF_8));

            Pattern startRe = Pattern.compile("(?:^|\\n)" + Pattern.quote(startTag) + "[^\\n]*\\n");
            Pattern endRe = Pattern.compile(Pattern.quote(endTag) + "[^\\n]*\\n");

            long deadline = System.currentTimeMillis() + Math.max(200L, timeoutSec * 1000L);
            ByteArrayOutputStream buf = new ByteArrayOutputStream();
            while (System.currentTimeMillis() < deadline) {
                byte[] chunk = s.readTerminal();
                if (chunk.length == 0) {
                    Thread.sleep(10);
                    continue;
                }
                buf.write(chunk, 0, chunk.length);
                String text = new String(buf.toByteArray(), StandardCharsets.UTF_8)
                        .replace("\r\n", "\n").replace('\r', '\n');
                Matcher ms = startRe.matcher(text);
                if (!ms.find()) continue;
                int bodyStart = ms.end();
                Matcher me = endRe.matcher(text);
                me.region(bodyStart, text.length());
                if (me.find()) {
                    return text.substring(bodyStart, me.start());
                }
            }
            byte[] all = buf.toByteArray();
            int tailLen = Math.min(160, all.length);
            String tail = new String(all, all.length - tailLen, tailLen, StandardCharsets.UTF_8);
            throw new RuntimeException("相机终端命令超时 (" + timeoutSec + "s): " + clean + " 尾部=" + tail.replace("\n", " "));
        }
    }

    // -------------------- upload & system helpers --------------------

    private static void validateTmpbtPath(String remote) {
        if (!remote.matches("^/tmp_bt/[A-Za-z0-9._-]+$") || remote.contains("..")) {
            throw new IllegalArgumentException("不安全的远程路径: " + remote);
        }
    }

    public static void uploadTmpbt(SenserSession s, String remote, byte[] data, boolean executable, Logger log) throws Exception {
        validateTmpbtPath(remote);
        if (data.length == 0 || data.length > 8 * 1024 * 1024) throw new IllegalArgumentException("上传文件大小异常: " + data.length);
        String wantMd5 = md5Hex(data);
        String cur = s.shell.run("if [ -f " + remote + " ]; then /bin/busybox md5sum " + remote + "; fi").trim();
        if (!fullMatchMd5(cur, wantMd5, remote)) {
            s.senserWriteFile(remote, data);
            String got = s.shell.run("/bin/busybox md5sum " + remote).trim();
            if (!fullMatchMd5(got, wantMd5, remote)) {
                throw new RuntimeException("上传 MD5 校验失败: " + remote + " 期望=" + wantMd5 + " 实际=" + got);
            }
            log.log("[OK] 已上传并校验 MD5: " + remote + " (" + data.length + " B)");
        }
        if (executable) {
            String rc = s.shell.run("/bin/busybox chmod 700 " + remote + "; echo RC_$?");
            if (!rc.contains("RC_0")) throw new RuntimeException("chmod 700 失败: " + rc);
        }
    }

    private static boolean fullMatchMd5(String line, String wantMd5, String remote) {
        Matcher m = Pattern.compile(Pattern.quote(wantMd5) + "\\s+" + Pattern.quote(remote)).matcher(line);
        return m.matches();
    }

    public static void checkTmpbtSpace(SenserSession s, int needBytes, Logger log) throws Exception {
        String mounts = s.shell.run("/bin/busybox grep ' /tmp_bt ' /proc/mounts").trim();
        boolean isTmpfs = Pattern.compile("^\\S+\\s+/tmp_bt\\s+tmpfs\\s", Pattern.MULTILINE).matcher(mounts).find();
        if (isTmpfs) {
            s.shell.run("mount -o remount,size=16M /tmp_bt");
        } else if (mounts.isEmpty()) {
            String dirOk = s.shell.run("if [ -d /tmp_bt ]; then echo DIR_OK; fi");
            if (!dirOk.contains("DIR_OK")) throw new RuntimeException("/tmp_bt 目录不存在，拒绝继续以保护机身 Flash");
            log.log("[*] 相机未挂载 /tmp_bt（蓝牙关闭或飞行模式），正在挂载 16MB 纯内存 tmpfs（零 Flash 写入）...");
            s.shell.run("mount -t tmpfs -o size=16M none /tmp_bt");
            mounts = s.shell.run("/bin/busybox grep ' /tmp_bt ' /proc/mounts").trim();
            if (!Pattern.compile("^\\S+\\s+/tmp_bt\\s+tmpfs\\s", Pattern.MULTILINE).matcher(mounts).find()) {
                throw new RuntimeException("挂载 /tmp_bt tmpfs 失败，拒绝继续以保护 Flash: " + mounts);
            }
        } else {
            throw new RuntimeException("/tmp_bt 不是 tmpfs 分区，为保护机身 Flash 终止操作: " + mounts);
        }
        String dfOut = s.shell.run("/bin/busybox df -k /tmp_bt 2>/dev/null || true");
        Integer availKb = null;
        String[] lines = dfOut.split("\\n");
        for (int i = 1; i < lines.length; i++) {
            String[] cols = lines[i].trim().split("\\s+");
            if (cols.length >= 4 && cols[3].matches("\\d+")) {
                availKb = Integer.parseInt(cols[3]);
                break;
            }
        }
        int needKb = (needBytes / 1024) + 1024;
        if (availKb != null && availKb < needKb) {
            throw new RuntimeException("/tmp_bt 可用内存不足: 剩余 " + availKb + " KB < 需要 " + needKb + " KB");
        }
    }

    public static int getVerifiedImPid(SenserSession s, Logger log) throws Exception {
        String raw = s.shell.run("/bin/busybox pidof im.elf").trim();
        String[] toks = raw.split("\\s+");
        int count = 0, pid = -1;
        for (String t : toks) {
            if (t.matches("\\d+")) { count++; pid = Integer.parseInt(t); }
        }
        if (count != 1 || pid <= 0) throw new RuntimeException("im.elf PID 异常: " + raw);
        String comm = s.shell.run("/bin/busybox cat /proc/" + pid + "/comm 2>/dev/null || true").trim();
        if (!"im.elf".equals(comm)) throw new RuntimeException("/proc/" + pid + "/comm 校验失败: " + comm);
        log.log("[*] im.elf PID = " + pid + "（comm 校验通过）");
        return pid;
    }

    private static Long parseMapRxBase(String maps, String suffix) {
        for (String line : maps.split("\\n")) {
            String[] parts = line.trim().split("\\s+");
            if (parts.length >= 6 && parts[parts.length - 1].endsWith(suffix) && "r-xp".equals(parts[1])) {
                String baseHex = parts[0].split("-")[0];
                return Long.parseLong(baseHex, 16);
            }
        }
        return null;
    }

    private static int parseSyscallResult(String text) {
        Matcher rc = Pattern.compile("(?:^|\\s)SVC_RC_(\\d+)\\s*$").matcher(text);
        Matcher scalar = Pattern.compile("(?:^|\\s)([a-f0-9]{8})\\s+SVC_RC_0\\s*$").matcher(text);
        if (!rc.find() || !"0".equals(rc.group(1)) || !scalar.find()) {
            throw new RuntimeException("远程系统调用失败: " + text.trim());
        }
        long val = Long.parseLong(scalar.group(1), 16);
        if (val >= 0xfffff001L) {
            long errno = (1L << 32) - val;
            throw new RuntimeException("远程 syscall 返回 errno " + errno);
        }
        return (int) val;
    }

    private static byte[] readMemBytes(SenserSession s, String reader, long addr, int length) throws Exception {
        String hex = s.shell.run(String.format("%s 0x%x %d", reader, addr, length)).trim().replace(" ", "").replace("\n", "");
        byte[] out = new byte[hex.length() / 2];
        for (int i = 0; i < out.length; i++) {
            out[i] = (byte) Integer.parseInt(hex.substring(2 * i, 2 * i + 2), 16);
        }
        if (out.length != length) throw new RuntimeException("读取内存长度不符 " + out.length + "/" + length);
        return out;
    }

    private static void validateArm32So(byte[] d) {
        if (d.length < 4096 || d.length > 4 * 1024 * 1024) throw new IllegalArgumentException("插件大小越界: " + d.length);
        if (d[0] != 0x7f || d[1] != 'E' || d[2] != 'L' || d[3] != 'F') throw new IllegalArgumentException("插件不是 ELF");
        if (d[4] != 1 || d[5] != 1) throw new IllegalArgumentException("插件不是 ELF32 小端");
        int type = (d[16] & 0xff) | ((d[17] & 0xff) << 8);
        int mach = (d[18] & 0xff) | ((d[19] & 0xff) << 8);
        if (type != 3 || mach != 40) throw new IllegalArgumentException("插件 ELF 类型/架构不符");
    }

    private static void validateArm32Ko(byte[] d) {
        if (d.length < 4096 || d.length > 4 * 1024 * 1024) throw new IllegalArgumentException("内核模块大小越界: " + d.length);
        if (d[0] != 0x7f || d[1] != 'E' || d[2] != 'L' || d[3] != 'F') throw new IllegalArgumentException("内核模块不是 ELF");
        if (d[4] != 1 || d[5] != 1) throw new IllegalArgumentException("内核模块不是 ELF32 小端");
        int type = (d[16] & 0xff) | ((d[17] & 0xff) << 8);
        int mach = (d[18] & 0xff) | ((d[19] & 0xff) << 8);
        if (type != 1 || mach != 40) throw new IllegalArgumentException("内核模块 ELF 类型/架构不符 (需 ET_REL ARM32)");
    }

    /** Hard safety gate: only ILCE-7RM3A fw 1.00 build 37161_01.2021032401 is supported. */
    public static void checkCameraFirmware(SenserSession s, Logger log) throws Exception {
        String ver = s.shell.run("/bin/busybox cat /version.txt 2>/dev/null || true").trim();
        if (!EXPECTED_FW_BUILD.equals(ver)) {
            throw new RuntimeException("固件预检未通过：本注入器仅支持 ILCE-7RM3A fw 1.00 build "
                    + EXPECTED_FW_BUILD + "，相机当前 /version.txt=" + (ver.isEmpty() ? "(空)" : ver)
                    + "。已停止，避免变砖。");
        }
        log.log("[OK] 相机固件预检通过: " + ver);
    }

    // -------------------- public high-level flows (Senser link required) --------------------

    public static boolean isModuleLive(SenserSession s) throws Exception {
        return s.shell.run("if [ -f /tmp_bt/addon_live ]; then echo LIVE_YES; fi").contains("LIVE_YES");
    }

    /** Clean module unload via addon_quit + marker cleanup (equivalent to r3a_inject.py --quit). */
    public static void quitAndClean(SenserSession s, Logger log) throws Exception {
        log.log("[*] 写入卸载标记 /tmp_bt/addon_quit，让模块自行移除所有钩子...");
        s.shell.run(": > /tmp_bt/addon_quit; echo QUIT_RC_$?");
        Thread.sleep(2500);
        String tail = s.shell.run("/bin/busybox tail -n 20 /tmp_bt/addon.log 2>/dev/null || true");
        for (String line : tail.split("\\n")) {
            String l = line.trim();
            if (l.contains("QUIT") || l.contains("RESTORED")) log.log("  [log] " + l);
        }
        String clean = s.shell.run("rm -f /tmp_bt/addon_live /tmp_bt/addon_quit /tmp_bt/addon_off; echo CLEAN_RC_$?");
        if (!clean.contains("CLEAN_RC_0")) throw new RuntimeException("清理注入标记失败: " + clean);
        log.log("[OK] 旧模块钩子已卸载，标记已清理（FL4 内核驱动按设计保留可复用）");
    }

    /** Upload ABI v3 FL4 .ko and insmod into kernel RAM (zero flash writes). Returns true on success. */
    public static boolean installKmod(SenserSession s, byte[] koBytes, Logger log) throws Exception {
        validateArm32Ko(koBytes);
        String existing = s.shell.run("cat /proc/modules").trim();
        if (existing.matches("(?s).*\\ba7r3_fl4\\b.*")) {
            log.log("[*] 内核模块 a7r3_fl4 已在本次开机 RAM 内常驻（.ko 不可 rmmod），复用并在注入后校验 ABI v3。");
            return true;
        }
        checkTmpbtSpace(s, koBytes.length + 65536, log);
        String remote = "/tmp_bt/a7r3_fl4_r3a.ko";
        for (int attempt = 1; attempt <= 3; attempt++) {
            try {
                s.shell.run("rm -f " + remote + " 2>&1; echo RM_$?");
                uploadTmpbt(s, remote, koBytes, false, log);
                // NEVER rmmod a7r3_fl4: the FL4 engine cannot be safely unloaded in RAM.
                String out = s.shell.run("insmod " + remote + " 2>&1; echo RC_$?", 60).trim();
                log.log("[*] insmod 返回: " + out.replace("\n", " | "));
                if (out.contains("RC_0")) {
                    Thread.sleep(500);
                    String dmesg = s.shell.run("/bin/busybox dmesg | /bin/busybox tail -5 2>/dev/null || true");
                    for (String line : dmesg.split("\\n")) {
                        if (line.contains("fl4") || line.contains("FL4")) log.log("  [dmesg] " + line.trim());
                    }
                    return true;
                }
                if (out.contains("File exists")) {
                    log.log("[OK] 内核模块已存在（File exists），视为就绪。");
                    return true;
                }
            } catch (Exception e) {
                log.log("[!] .ko 安装第 " + attempt + " 次异常: " + e.getMessage());
            }
            if (attempt < 3) {
                log.log("[!] .ko 安装未成功，3 秒后重试 (" + (attempt + 1) + "/3)...");
                Thread.sleep(3000);
            }
        }
        return false;
    }

    /**
     * Full SA2 deployment onto an established Senser terminal session:
     * optional clean unload of live module -> install/reuse FL4 kmod -> ptrace dlopen SA2 .so -> verdict.
     * Returns human-readable verdict summary; throws on hard failure.
     */
    public static String deploySa2(SenserSession s, byte[] soBytes, byte[] koBytes, byte[] hudBytes, Logger log) throws Exception {
        validateArm32So(soBytes);
        validateArm32Ko(koBytes);
        checkCameraFirmware(s, log);

        s.shell.run("echo -n 'keepalive' > /sys/power/wake_lock 2>/dev/null || true");
        checkTmpbtSpace(s, soBytes.length + 131072, log);

        if (isModuleLive(s)) {
            log.log("[!] 检测到相机 RAM 中正在运行旧模块 (addon_live)，自动执行干净卸载后再注入...");
            quitAndClean(s, log);
        }

        log.log("=== 步骤 1/2：内核 LUT 引擎 (FL4 ABI v3 .ko) ===");
        boolean kmodOk = installKmod(s, koBytes, log);
        if (!kmodOk) {
            log.log("[!] 警告：内核 LUT 引擎加载失败。菜单和拍摄辅助仍可用，但 LUT 胶片滤镜不会生效。");
        }

        log.log("=== 步骤 2/2：注入拍摄扩展主模块 (SA2 .so) ===");
        int pid = getVerifiedImPid(s, log);
        String maps = s.shell.run("cat /proc/" + pid + "/maps");
        String[] requiredLibs = {"/libc-2.11.2.so", "/libdl-2.11.2.so", "/libObj.so", "/viewUnified2.so", "/libBizFw.so", "/libInfraFsys.so"};
        for (String lib : requiredLibs) {
            if (parseMapRxBase(maps, lib) == null) {
                throw new RuntimeException("im.elf 未映射预期固件库 " + lib + "，机型/固件不匹配，拒绝注入");
            }
        }
        long libcBase = parseMapRxBase(maps, "/libc-2.11.2.so");
        long libdlBase = parseMapRxBase(maps, "/libdl-2.11.2.so");

        String reader = "/tmp_bt/sdk_show_hex";
        String writer = "/tmp_bt/sdk_mem_writer";
        uploadTmpbt(s, reader, ArmTemplates.buildShowHexElf(pid), true, log);
        uploadTmpbt(s, writer, ArmTemplates.buildMemWriterElf(pid), true, log);

        long svcAddr = libcBase + ArmTemplates.LIBC_SVC_OFF;
        byte[] svcWord = readMemBytes(s, reader, svcAddr, 4);
        if (!(svcWord[0] == 0 && svcWord[1] == 0 && svcWord[2] == 0 && (svcWord[3] & 0xff) == 0xef)) {
            throw new RuntimeException("libc svc #0 指令指纹校验失败，拒绝继续（防错机型偏移）");
        }
        log.log("[OK] libc svc #0 与 libdl 偏移指纹校验通过 (A7R3A 偏移 dlopen=0xBB1)");

        s.shell.run("rm -f /tmp_bt/addon_quit /tmp_bt/addon_off; : > /tmp_bt/addon_arm");
        s.shell.run("rm -f /tmp_bt/addon_open");

        String targetSo = null;
        for (int idx = 1; idx < 32; idx++) {
            String cand = idx == 1 ? "/tmp_bt/addon_ram.so" : "/tmp_bt/addon_ram_" + idx + ".so";
            if (!maps.contains(cand)) { targetSo = cand; break; }
        }
        if (targetSo == null) {
            throw new RuntimeException("本轮开机热加载槽位已耗尽 (31 个)，请重启相机（拔电池 10 秒）后再注入");
        }

        if (hudBytes != null && hudBytes.length > 0) {
            uploadTmpbt(s, "/tmp_bt/dual_hud_payload.bin", hudBytes, false, log);
        }
        uploadTmpbt(s, targetSo, soBytes, true, log);

        long mmapBase = 0;
        boolean mmapDone = false;
        try {
            byte[] mmapElf = ArmTemplates.buildMmapElf(pid, svcAddr);
            uploadTmpbt(s, "/tmp_bt/sdk_mmap", mmapElf, true, log);
            mmapBase = parseSyscallResult(s.shell.run("/tmp_bt/sdk_mmap; echo SVC_RC_$?")) & 0xffffffffL;
            if (mmapBase == 0 || (mmapBase & 0xfff) != 0 || mmapBase >= 0xbf000000L) {
                throw new RuntimeException("远程 mmap2 返回异常地址: " + Long.toHexString(mmapBase));
            }
            mmapDone = true;
            log.log(String.format("[*] 远程内存页分配成功: 0x%08x", mmapBase));

            byte[] stubBlob = ArmTemplates.buildDlopenStubBlob(
                    mmapBase, libdlBase + ArmTemplates.LIBDL_DLOPEN_OFF, libdlBase + ArmTemplates.LIBDL_DLERROR_OFF, targetSo);
            uploadTmpbt(s, "/tmp_bt/sdk_stub.bin", stubBlob, false, log);
            String wr = s.shell.run(String.format("%s 0x%x /tmp_bt/sdk_stub.bin; echo WR_$?", writer, mmapBase));
            if (!wr.contains("WR_0")) throw new RuntimeException("mem_writer 写入桩代码失败: " + wr);

            byte[] cflushElf = ArmTemplates.buildCflushElf(pid, svcAddr, mmapBase, mmapBase + 0x1000);
            uploadTmpbt(s, "/tmp_bt/sdk_cflush", cflushElf, true, log);
            parseSyscallResult(s.shell.run("/tmp_bt/sdk_cflush; echo SVC_RC_$?"));

            long trapAddr = mmapBase + ArmTemplates.dlopenTrapOffset();
            byte[] dlElf = ArmTemplates.buildRemoteDlopenElf(pid, mmapBase, mmapBase + 0xf800L, trapAddr);
            uploadTmpbt(s, "/tmp_bt/sdk_dlopen", dlElf, true, log);
            log.log("[*] 正在远程 dlopen 加载扩展（相机屏幕短暂卡顿数秒属正常）...");
            String dlOut = s.shell.run("/tmp_bt/sdk_dlopen; echo DL_RC_$?", 25);
            if (!dlOut.contains("DL_RC_0")) throw new RuntimeException("remote_dlopen 执行失败: " + dlOut.trim());

            long resAddr = mmapBase + 0x200L;
            byte[] resBytes = readMemBytes(s, reader, resAddr, 8);
            long handle = (resBytes[0] & 0xffL) | ((resBytes[1] & 0xffL) << 8) | ((resBytes[2] & 0xffL) << 16) | ((resBytes[3] & 0xffL) << 24);
            log.log(String.format("[OK] dlopen(%s) -> handle=0x%08x", targetSo, handle));
            if (handle == 0) throw new RuntimeException("dlopen 返回 NULL 句柄，模块加载失败！");
        } finally {
            if (mmapDone) {
                try {
                    byte[] muElf = ArmTemplates.buildMunmapElf(pid, svcAddr, mmapBase);
                    uploadTmpbt(s, "/tmp_bt/sdk_munmap", muElf, true, log);
                    parseSyscallResult(s.shell.run("/tmp_bt/sdk_munmap; echo SVC_RC_$?"));
                } catch (Exception e) {
                    log.log("[!] 清理远程临时内存页警告（可忽略）: " + e.getMessage());
                }
            }
        }

        Thread.sleep(1200);
        String logTail = s.shell.run("/bin/busybox tail -n 120 /tmp_bt/addon.log 2>/dev/null || echo '(no log)'", 15);
        String verdict;
        boolean tab7 = logTail.contains("SDK_TAB7_INSTALLED=0x1");
        boolean saBasic = logTail.contains("SA_READY_BASIC=0x1");
        boolean evReady = logTail.contains("SA_READY_EV=0x1") || logTail.contains("SDK_EVDIAL_READY=0x1");
        boolean lutAbi = logTail.contains("SDK_LUT_ABI=0x3");
        if (kmodOk && logTail.contains("SDK_LUT_ABI=") && !lutAbi) {
            throw new RuntimeException("内核 LUT ABI 校验失败：相机 RAM 中残留旧版 a7r3_fl4 内核模块，"
                    + "与新版 ABI v3 不兼容（.ko 不可 rmmod）。请关机并拔电池约 10 秒彻底断电后重新注入。");
        }

        log.log("---- 相机日志关键就绪标志 ----");
        for (String line : logTail.split("\\n")) {
            String t = line.trim();
            if (t.startsWith("SDK_TAB7") || t.startsWith("SA_READY") || t.startsWith("SDK_LUT_ABI")
                    || t.startsWith("SDK_LUT_READY") || t.startsWith("SDK_EVDIAL") || t.startsWith("SDK_CFG")) {
                log.log("  " + t);
            }
        }

        if (tab7 && saBasic) {
            StringBuilder sb = new StringBuilder();
            sb.append("VERDICT: PASS — SA2 扩展注入成功！\n");
            sb.append("菜单 Tab7: 正常\n拍摄辅助 SA: 正常");
            sb.append(evReady ? "（含长按调 EV）\n" : "\n");
            sb.append(lutAbi ? "LUT 内核引擎 (ABI v3): 已连接\n" : "LUT 内核引擎: 待检测/未连接（若滤镜无效请重注）\n");
            sb.append("菜单入口：MENU → 第 7 类「拓展菜单」→ 第 4 页 / 第 5 页「操控与记忆」。");
            verdict = sb.toString();
        } else {
            throw new RuntimeException("注入后日志校验未通过（tab7=" + tab7 + ", sa=" + saBasic + "）。请拔电池 10 秒后重试。");
        }
        return verdict;
    }

    public static String readStatus(SenserSession s) throws Exception {
        StringBuilder sb = new StringBuilder();
        sb.append("im.elf PID: ").append(s.shell.run("/bin/busybox pidof im.elf").trim()).append('\n');
        sb.append("内核模块: ").append(s.shell.run("cat /proc/modules | /bin/busybox grep a7r3_fl4 || echo '(未加载 FL4)'").trim()).append('\n');
        sb.append("/tmp_bt 文件:\n").append(s.shell.run("/bin/busybox ls -l /tmp_bt 2>/dev/null || true")).append('\n');
        sb.append("addon.log 尾部:\n").append(s.shell.run("/bin/busybox tail -n 60 /tmp_bt/addon.log 2>/dev/null || echo '(无日志)'"));
        return sb.toString();
    }
}
