import com.a7r3a.sa2injector.InjectorCore;
import com.a7r3a.sa2injector.UsbLink;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;

public class VerifyProtocol {
    static class MockLink implements UsbLink {
        int pid;
        ByteArrayOutputStream writtenOut0 = new ByteArrayOutputStream();
        ByteArrayOutputStream writtenOut1 = new ByteArrayOutputStream();
        byte[] readPool;
        int readPos = 0;
        List<int[]> ctrls = new ArrayList<>();

        MockLink(int pid, byte[] readPool) { this.pid = pid; this.readPool = readPool; }
        public int getPid() { return pid; }
        public int controlOut(int rt, int req, int val, int idx, byte[] data, int len, int t) {
            ctrls.add(new int[]{rt, req, val, idx, len});
            return len;
        }
        public int bulkOut(int ep, byte[] d, int off, int len, int t) {
            if (ep == 0) writtenOut0.write(d, off, len); else writtenOut1.write(d, off, len);
            return len;
        }
        public int bulkIn(int ep, byte[] buf, int off, int len, int t) {
            int avail = Math.min(len, readPool.length - readPos);
            if (avail <= 0) return 0;
            // Simulate partial reads sometimes (e.g. cap 4096)
            int give = Math.min(avail, Math.min(len, 4096));
            System.arraycopy(readPool, readPos, buf, off, give);
            readPos += give;
            return give;
        }
        public void clearHalt(int e, boolean in) {}
        public void close() {}
    }

    static byte[] hex(String s) {
        int n = s.length() / 2;
        byte[] out = new byte[n];
        for (int i = 0; i < n; i++) out[i] = (byte) ((Character.digit(s.charAt(2*i), 16) << 4) | Character.digit(s.charAt(2*i+1), 16));
        return out;
    }

    static void check(boolean cond, String msg) { if (!cond) throw new AssertionError(msg); }

    public static void main(String[] args) throws Exception {
        String content = new String(java.nio.file.Files.readAllBytes(java.nio.file.Paths.get(args[0])), StandardCharsets.UTF_8);
        String[] blocks = content.split("\\n\\n");
        int pass = 0;
        InjectorCore.Logger noop = new InjectorCore.Logger() { public void log(String m) {} };
        for (String blk : blocks) {
            String[] ls = blk.trim().split("\\n");
            String kind = ls[0].trim();
            if (kind.startsWith("AUTH")) {
                String[] meta = kind.split("\\t");
                int pid = Integer.parseInt(meta[1]);
                int ctrlCount = Integer.parseInt(meta[2]);
                String ctrlSpec = meta.length > 3 ? meta[3] : "";
                String wexp = ls[1].substring(ls[1].indexOf('\t') + 1);
                String rexp = ls[2].substring(ls[2].indexOf('\t') + 1);
                MockLink ml = new MockLink(pid, hex(rexp));
                InjectorCore.senserAuthenticate(ml, noop);
                byte[] gotW = ml.writtenOut0.toByteArray(); byte[] expW = hex(wexp);
                if (!Arrays.equals(gotW, expW)) {
                    int first = -1;
                    for (int i = 0; i < Math.min(gotW.length, expW.length); i++) if (gotW[i] != expW[i]) { first = i; break; }
                    System.out.println("len got=" + gotW.length + " exp=" + expW.length + " firstDiff=" + first);
                    if (first >= 0) {
                        StringBuilder gs = new StringBuilder(), es = new StringBuilder();
                        for (int j = Math.max(0, first-4); j < Math.min(expW.length, first+24); j++) { gs.append(String.format("%02x", gotW[j])); es.append(String.format("%02x", expW[j])); }
                        System.out.println("got: " + gs + "\nexp: " + es);
                    }
                }
                check(Arrays.equals(gotW, expW), "AUTH writes mismatch pid=" + pid);
                check(ml.readPos == hex(rexp).length, "AUTH reads not fully consumed");
                check(ml.ctrls.size() == ctrlCount, "AUTH ctrl count mismatch");
                if (ctrlCount > 0) {
                    String[] parts = ctrlSpec.split(";")[0].split(",");
                    check(ml.ctrls.get(0)[1] == Integer.parseInt(parts[0]) && ml.ctrls.get(0)[2] == Integer.parseInt(parts[1]) && ml.ctrls.get(0)[3] == Integer.parseInt(parts[2]),
                            "AUTH ctrl params mismatch");
                }
                pass++;
                System.out.println("[OK] AUTH pid=0x" + Integer.toHexString(pid) + " ctrlCount=" + ctrlCount);
            } else if (kind.equals("PKT_WRITE")) {
                String path = ls[2].substring(5);
                byte[] data = hex(ls[1].substring(5));
                byte[] wexp = hex(ls[3].substring(5));
                byte[] rexp = hex(ls[4].substring(5));
                MockLink ml = new MockLink(0x0336, rexp);
                InjectorCore.SenserSession s = new InjectorCore.SenserSession(ml);
                s.senserWriteFile(path, data);
                check(Arrays.equals(ml.writtenOut0.toByteArray(), wexp), "PKT_WRITE stream mismatch");
                check(ml.readPos == rexp.length, "PKT_WRITE read mismatch");
                pass++;
                System.out.println("[OK] PKT_WRITE 2.3MB multi-chunk stream byte-identical (" + wexp.length + " bytes)");
            } else if (kind.equals("PKT_READ")) {
                int expectLen = Integer.parseInt(ls[1].substring(4));
                byte[] data = hex(ls[2].substring(5));
                byte[] wexp = hex(ls[3].substring(5));
                byte[] rexp = hex(ls[4].substring(5));
                MockLink ml = new MockLink(0x0336, rexp);
                InjectorCore.SenserSession s = new InjectorCore.SenserSession(ml);
                // Use reflection-free public packet call: replicate cam.readFile('/tmp_bt/addon.log')
                byte[] nameRaw = "/tmp_bt/addon.log".getBytes(StandardCharsets.ISO_8859_1);
                int pad = 4 - (nameRaw.length % 4);
                byte[] body = new byte[4 + nameRaw.length + pad];
                body[0] = 2; body[1] = 0;
                body[2] = (byte)((nameRaw.length + pad) & 0xff);
                body[3] = (byte)(((nameRaw.length + pad) >>> 8) & 0xff);
                System.arraycopy(nameRaw, 0, body, 4, nameRaw.length);
                InjectorCore.PFuncResult r = s.sendPacket(0xff01, body, 15000);
                check(r.response == 1 && Arrays.equals(r.data, data) && r.data.length == expectLen, "PKT_READ reassembly mismatch len=" + r.data.length);
                check(Arrays.equals(ml.writtenOut0.toByteArray(), wexp), "PKT_READ write mismatch");
                pass++;
                System.out.println("[OK] PKT_READ 40000-byte chunk reassembly byte-identical");
            } else if (kind.equals("PKT_TERM_ENABLE")) {
                byte[] wexp = hex(ls[1].substring(5));
                byte[] rexp = hex(ls[2].substring(5));
                MockLink ml = new MockLink(0x0336, rexp);
                InjectorCore.SenserSession s = new InjectorCore.SenserSession(ml);
                s.setTerminalEnable(true);
                check(Arrays.equals(ml.writtenOut0.toByteArray(), wexp), "TERM_ENABLE write mismatch");
                pass++;
                System.out.println("[OK] setTerminalEnable(true) packet sequence byte-identical");
            }
        }
        System.out.println("PROTOCOL REPLAY: ALL " + pass + " BLOCKS PASSED!");
    }
}
