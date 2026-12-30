import com.a7r3a.sa2injector.ArmTemplates;
import com.a7r3a.sa2injector.Sha1Faulty;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;

public class VerifyCore {
    static byte[] hexToBytes(String s) {
        int n = s.length() / 2;
        byte[] out = new byte[n];
        for (int i = 0; i < n; i++) out[i] = (byte) ((Character.digit(s.charAt(2 * i), 16) << 4) | Character.digit(s.charAt(2 * i + 1), 16));
        return out;
    }

    static void assertEq(byte[] a, byte[] b, String what) {
        if (!Arrays.equals(a, b)) {
            int diff = -1;
            for (int i = 0; i < Math.min(a.length, b.length); i++) {
                if (a[i] != b[i]) { diff = i; break; }
            }
            throw new AssertionError(what + " mismatch! len java=" + a.length + " py=" + b.length + " firstDiffAt=" + diff);
        }
    }

    public static void main(String[] args) throws Exception {
        String path = args[0];
        int pass = 0;
        try (BufferedReader br = new BufferedReader(new InputStreamReader(new FileInputStream(path), StandardCharsets.UTF_8))) {
            String line;
            while ((line = br.readLine()) != null) {
                if (line.trim().isEmpty()) continue;
                String[] parts = line.split("\t");
                String kind = parts[0];
                String[] ps = parts[1].split(",");
                byte[] expected = hexToBytes(parts[2]);
                switch (kind) {
                    case "MW":
                        assertEq(ArmTemplates.buildMemWriterElf(Integer.parseInt(ps[0])), expected, kind); break;
                    case "SH":
                        assertEq(ArmTemplates.buildShowHexElf(Integer.parseInt(ps[0])), expected, kind); break;
                    case "MMAP":
                        assertEq(ArmTemplates.buildMmapElf(Integer.parseInt(ps[0]), Long.parseLong(ps[1])), expected, kind); break;
                    case "CFLUSH":
                        assertEq(ArmTemplates.buildCflushElf(Integer.parseInt(ps[0]), Long.parseLong(ps[1]), Long.parseLong(ps[2]), Long.parseLong(ps[3])), expected, kind); break;
                    case "MUNMAP":
                        assertEq(ArmTemplates.buildMunmapElf(Integer.parseInt(ps[0]), Long.parseLong(ps[1]), Long.parseLong(ps[2])), expected, kind); break;
                    case "STUB":
                        assertEq(ArmTemplates.buildDlopenStubBlob(Long.parseLong(ps[0]), Long.parseLong(ps[1]), Long.parseLong(ps[2]), ps[3]), expected, kind); break;
                    case "RD":
                        assertEq(ArmTemplates.buildRemoteDlopenElf(Integer.parseInt(ps[0]), Long.parseLong(ps[1]), Long.parseLong(ps[2]), Long.parseLong(ps[3])), expected, kind); break;
                    case "SHA1F":
                        assertEq(Sha1Faulty.sha1Faulty(hexToBytes(ps[0])), expected, kind + " len=" + (ps[0].length() / 2)); break;
                    default:
                        throw new IllegalArgumentException(kind);
                }
                pass++;
            }
        }
        System.out.println("ALL " + pass + " VECTORS PASSED BYTE-FOR-BYTE!");
    }
}
