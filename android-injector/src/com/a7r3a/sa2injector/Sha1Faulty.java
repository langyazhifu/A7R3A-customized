package com.a7r3a.sa2injector;

/** Sony Senser buggy SHA-1 variant: bit length field uses (length & 0x1f) * 8 instead of length * 8. */
public final class Sha1Faulty {
    private Sha1Faulty() {}

    public static byte[] sha1Faulty(byte[] message) {
        int length = message.length & 0x1f;
        int padZeros = (56 - ((message.length + 1) % 64) + 64) % 64;
        byte[] full = new byte[message.length + 1 + padZeros + 8];
        System.arraycopy(message, 0, full, 0, message.length);
        full[message.length] = (byte) 0x80;
        long bitLen = (long) length * 8L;
        for (int i = 0; i < 8; i++) {
            full[full.length - 1 - i] = (byte) ((bitLen >>> (8 * i)) & 0xff);
        }

        int h0 = 0x67452301, h1 = 0xEFCDAB89, h2 = 0x98BADCFE, h3 = 0x10325476, h4 = 0xC3D2E1F0;
        int[] w = new int[80];
        for (int off = 0; off < full.length; off += 64) {
            for (int i = 0; i < 16; i++) {
                int j = off + i * 4;
                w[i] = ((full[j] & 0xff) << 24) | ((full[j + 1] & 0xff) << 16)
                        | ((full[j + 2] & 0xff) << 8) | (full[j + 3] & 0xff);
            }
            for (int i = 16; i < 80; i++) w[i] = Integer.rotateLeft(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
            int a = h0, b = h1, c = h2, d = h3, e = h4;
            for (int i = 0; i < 80; i++) {
                int f, k;
                if (i < 20) {
                    f = d ^ (b & (c ^ d));
                    k = 0x5A827999;
                } else if (i < 40) {
                    f = b ^ c ^ d;
                    k = 0x6ED9EBA1;
                } else if (i < 60) {
                    f = (b & c) | (b & d) | (c & d);
                    k = 0x8F1BBCDC;
                } else {
                    f = b ^ c ^ d;
                    k = 0xCA62C1D6;
                }
                int t = Integer.rotateLeft(a, 5) + f + e + k + w[i];
                e = d;
                d = c;
                c = Integer.rotateLeft(b, 30);
                b = a;
                a = t;
            }
            h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
        }
        byte[] out = new byte[20];
        int[] hs = {h0, h1, h2, h3, h4};
        for (int i = 0; i < 5; i++) {
            out[i * 4] = (byte) (hs[i] >>> 24);
            out[i * 4 + 1] = (byte) (hs[i] >>> 16);
            out[i * 4 + 2] = (byte) (hs[i] >>> 8);
            out[i * 4 + 3] = (byte) hs[i];
        }
        return out;
    }
}
