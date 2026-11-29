package com.dsrnative.app;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.attribute.BasicFileAttributes;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Objects;
import java.util.Set;

/** Local, read-only Switch SL2 reader. No game-memory hooks, network or writes. */
public final class SaveReader {
    private static final int HASHED = 0x60000, BLOCK = HASHED + 16, MAX_FILE = 8 * 1024 * 1024;
    private static final int[] STAT_OFFSETS = {0x9C, 0xA4, 0xAC, 0xB4, 0xBC, 0xE4, 0xC4, 0xCC};
    public enum Status { OK, EMPTY, MISSING, UNREADABLE, UNSUPPORTED, CHANGING, INTEGRITY_ERROR }

    public static final class Profile {
        public final int slot;
        public final long souls, level, hp, maxHp, stamina, maxStamina;
        // Name and humanity offsets matched a real Enhanced save and its status screen.
        // Covenant matched the no-covenant case; nonzero IDs and class still need device validation.
        // Never use local profile data as authentication or proof of the loaded character.
        public final String characterName;
        public final int characterClass, covenant, humanity;
        private final long[] attributes;
        private Profile(int slot, byte[] data, int b) {
            this.slot = slot;
            souls = u32(data, b + 0xF0); level = u32(data, b + 0xEC);
            hp = u32(data, b + 0x70); maxHp = u32(data, b + 0x78);
            stamina = u32(data, b + 0x8C); maxStamina = u32(data, b + 0x94);
            attributes = new long[STAT_OFFSETS.length];
            for (int i = 0; i < attributes.length; i++) attributes[i] = u32(data, b + STAT_OFFSETS[i]);
            characterName = readName(data, b + 0x104);
            characterClass = enumValue(data[b + 0x12A] & 255, 9);
            covenant = enumValue(data[b + 0x16F] & 255, 9);
            long h = u32(data, b + 0xE0);
            humanity = h <= 99 ? (int) h : -1;
        }
        public long[] attributes() { return attributes.clone(); }
    }

    public static final class Result {
        public final Status status;
        public final List<Profile> profiles;
        public final int invalidSlots;
        private Result(Status status, List<Profile> profiles, int invalidSlots) {
            this.status = status;
            this.profiles = Collections.unmodifiableList(new ArrayList<>(profiles));
            this.invalidSlots = invalidSlots;
        }
        private static Result of(Status status) {
            return new Result(status, Collections.emptyList(), 0);
        }
    }

    public static final String SAVE_NAME = "DRAKS0005.sl2";

    /** Prefer the file actually opened by the game; otherwise look only in its active save directory. */
    public static File locate(File directory, File observed) {
        if (observed != null && observed.isFile()) return observed;
        if (directory == null) return observed;
        File expected = new File(directory, SAVE_NAME);
        if (expected.isFile()) return expected;
        File[] matches = directory.listFiles(f -> f.isFile() && SAVE_NAME.equalsIgnoreCase(f.getName()));
        if (matches != null && matches.length == 1) return matches[0];
        return observed != null ? observed : expected;
    }

    /** Native fallback preserves the same parser and status semantics. */
    public static Result fromNative(byte[] data) {
        return data == null ? Result.of(Status.UNREADABLE) : data.length == 0
                ? Result.of(Status.CHANGING) : parse(data);
    }

    private File cachedFile;
    private BasicFileAttributes cachedStamp;
    private Result cached;
    private static boolean sameStamp(BasicFileAttributes a, BasicFileAttributes b) {
        return a != null && b != null && a.size() == b.size()
                && a.lastModifiedTime().equals(b.lastModifiedTime())
                && Objects.equals(a.fileKey(), b.fileKey());
    }

    /** Call on a worker thread. Successful snapshots cached by file identity, size and mtime. */
    public synchronized Result read(File file, boolean force) {
        if (file == null) return Result.of(Status.MISSING);
        try {
            BasicFileAttributes before = Files.readAttributes(file.toPath(), BasicFileAttributes.class);
            if (!before.isRegularFile() || before.size() < 0x40 || before.size() > MAX_FILE)
                return Result.of(Status.UNSUPPORTED);
            if (!force && file.equals(cachedFile) && sameStamp(before, cachedStamp) && cached != null)
                return cached;
            byte[] bytes = new byte[(int) before.size()];
            try (FileInputStream in = new FileInputStream(file)) {
                int off = 0;
                while (off < bytes.length) {
                    int n = in.read(bytes, off, bytes.length - off);
                    if (n <= 0) return Result.of(Status.CHANGING);
                    off += n;
                }
                if (in.read() != -1) return Result.of(Status.CHANGING);
            }
            BasicFileAttributes after = Files.readAttributes(file.toPath(), BasicFileAttributes.class);
            if (!sameStamp(before, after)) return Result.of(Status.CHANGING);
            Result result = parse(bytes);
            if (!sameStamp(after, Files.readAttributes(file.toPath(), BasicFileAttributes.class)))
                return Result.of(Status.CHANGING);
            if ((result.status == Status.OK || result.status == Status.EMPTY) && result.invalidSlots == 0) {
                cachedFile = file; cachedStamp = after; cached = result;
            } else { cachedFile = null; cachedStamp = null; cached = null; }
            return result;
        } catch (java.nio.file.NoSuchFileException e) {
            cachedFile = null; cachedStamp = null; cached = null;
            return Result.of(Status.MISSING);
        } catch (IOException | SecurityException e) {
            cachedFile = null; cachedStamp = null; cached = null;
            return Result.of(Status.UNREADABLE);
        }
    }

    /** Switch BND4 layout: first ten user entries, not the final system-data entry. */
    public static Result parse(byte[] data) {
        if (data == null || data.length < 0x40 || data.length > MAX_FILE
                || data[0] != 'B' || data[1] != 'N' || data[2] != 'D' || data[3] != '4')
            return Result.of(Status.UNSUPPORTED);
        long count = u32(data, 0x0C);
        if (count < 1 || count > 11 || 0x40 + count * 0x20 > data.length)
            return Result.of(Status.UNSUPPORTED);
        int tableEnd = 0x40 + (int) count * 0x20;
        List<Profile> profiles = new ArrayList<>();
        Set<Integer> bases = new HashSet<>();
        int invalid = 0, recognized = 0;
        MessageDigest md5;
        try { md5 = MessageDigest.getInstance("MD5"); }
        catch (NoSuchAlgorithmException e) { return Result.of(Status.UNSUPPORTED); }
        for (int i = 0; i < Math.min(10, count); i++) {
            long offset = u32(data, 0x40 + i * 0x20 + 0x10);
            if (offset < tableEnd || offset + BLOCK > data.length) { invalid++; continue; }
            int b = (int) offset;
            boolean overlap = false;
            for (int old : bases) if (Math.abs((long) old - b) < BLOCK) overlap = true;
            if (overlap) { invalid++; continue; }
            bases.add(b);
            // A genuine character has this capacity. Empty slots normally have no character data.
            md5.reset(); md5.update(data, b + 16, HASHED);
            byte[] digest = md5.digest();
            boolean good = true;
            for (int j = 0; j < 16; j++) good &= digest[j] == data[b + j];
            if (good) recognized++;
            else { invalid++; continue; }
            if (u32(data, b + 0x378) != 0x800) continue;
            if (u32(data, b + 0xEC) == 0) continue;
            profiles.add(new Profile(i + 1, data, b));
        }
        if (!profiles.isEmpty()) return new Result(Status.OK, profiles, invalid);
        if (invalid != 0) return new Result(Status.INTEGRITY_ERROR, profiles, invalid);
        return Result.of(recognized > 0 ? Status.EMPTY : Status.UNSUPPORTED);
    }

    private static long u32(byte[] a, int o) {
        return (a[o] & 255L) | ((a[o+1] & 255L) << 8) | ((a[o+2] & 255L) << 16) | ((a[o+3] & 255L) << 24);
    }
    private static int enumValue(int n, int max) { return n <= max ? n : -1; }
    private static String readName(byte[] data, int start) {
        int len = 0;
        // UTF-16LE and the start offset are confirmed on an Enhanced save. The conservative
        // 14-code-unit bound comes from the PTDE layout and needs a long-name fixture.
        while (len < 28 && (data[start + len] != 0 || data[start + len + 1] != 0)) len += 2;
        if (len == 0) return null;
        try {
            String s = StandardCharsets.UTF_16LE.newDecoder().onMalformedInput(CodingErrorAction.REPORT)
                    .onUnmappableCharacter(CodingErrorAction.REPORT)
                    .decode(ByteBuffer.wrap(data, start, len)).toString().trim();
            if (s.isEmpty()) return null;
            for (int i = 0; i < s.length();) {
                int c = s.codePointAt(i);
                if (Character.isISOControl(c) || Character.getType(c) == Character.FORMAT
                        || Character.getType(c) == Character.UNASSIGNED || c == 0xFFFD) return null;
                i += Character.charCount(c);
            }
            return s;
        } catch (CharacterCodingException e) { return null; }
    }
}
