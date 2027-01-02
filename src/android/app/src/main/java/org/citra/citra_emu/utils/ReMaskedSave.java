// SPDX-License-Identifier: GPL-2.0-or-later
package org.citra.citra_emu.utils;

import java.io.*;
import java.nio.file.*;
import java.util.Arrays;

/** USA Rev 1 MM3D serialized snapshot (8-byte MJR header followed by SaveData). */
public final class ReMaskedSave {
    public static final int SIZE = 0x13618, CRC = 0x1a88, HEARTS = 0x13a,
        HEALTH = 0x13c, RUPEES = 0x140, ITEMS = 0x17c, MASKS = 0x194,
        BOTTLES = 0x1ac, FLAGS = 0x1f8;
    private final byte[] original, draft;
    private final Path path;
    private final Path checkpoint;

    public ReMaskedSave(File directory, int slot) throws IOException {
        if (slot < 0 || slot > 2) throw new IllegalArgumentException("Invalid slot");
        path = directory.toPath().resolve("save" + slot + ".bin");
        checkpoint = directory.toPath().resolve("dekui-classic/slot-" + slot + ".dkcs");
        if (Files.size(path) != SIZE) throw new IOException("Unrecognized save size");
        original = Files.readAllBytes(path);
        draft = original.clone();
        if (draft.length != SIZE || draft[0] != 'M' || draft[1] != 'J' || draft[2] != 'R' ||
            draft[3] != 8 || word(CRC) != checksum(draft) || word(HEARTS) < 48 || word(HEARTS) > 320)
            throw new IOException("This slot does not contain a supported save.");
    }
    private static final int NAME = 0x128, NAME_LENGTH = 8;
    public String playerName() {
        StringBuilder name = new StringBuilder(NAME_LENGTH);
        for (int i = 0; i < NAME_LENGTH; ++i) {
            int ch = word(NAME + i * 2);
            if (ch == 0 || ch == 0xffff) break;
            name.append((char)ch);
        }
        return name.toString();
    }
    public static boolean validPlayerName(String name) {
        if (name.length() > NAME_LENGTH || name.trim().isEmpty()) return false;
        for (int i = 0; i < name.length(); ++i) {
            char ch = name.charAt(i);
            if (Character.isISOControl(ch) || Character.isSurrogate(ch) || ch >= 0xfffe ||
                ch == 0x2028 || ch == 0x2029) return false;
        }
        return true;
    }
    public void setPlayerName(String name) {
        if (!validPlayerName(name)) throw new IllegalArgumentException();
        for (int i = 0; i < NAME_LENGTH; ++i)
            putWord(NAME + i * 2, i < name.length() ? name.charAt(i) : 0);
    }
    // Three lottery draws and the spider house sequence precede the five digits.
    private static final int BOMBERS = 0x138f;
    public String bombersCode() {
        StringBuilder code = new StringBuilder(5);
        for (int i = 0; i < 5; ++i) {
            int digit = value(BOMBERS + i);
            if (digit < 1 || digit > 5 || code.indexOf(Integer.toString(digit)) >= 0) return "";
            code.append(digit);
        }
        return code.toString();
    }
    public void setBombersCode(String code) {
        if (code.length() != 5 || bombersCode().isEmpty()) throw new IllegalArgumentException();
        for (char digit = '1'; digit <= '5'; ++digit)
            if (code.indexOf(digit) < 0) throw new IllegalArgumentException();
        for (int i = 0; i < 5; ++i) draft[BOMBERS + i] = (byte)(code.charAt(i) - '0');
    }
    public ReMaskedSave(byte[] live) {
        if (live.length != 0x1395 || (live[0x1394] & 255) > 2) throw new IllegalArgumentException("Invalid active file");
        path = null;
        checkpoint = null;
        original = live.clone();
        draft = live.clone();
    }
    public void acceptLiveEdit() { System.arraycopy(draft, 0, original, 0, draft.length); }
    public byte[] baseline() { return original.clone(); }
    public byte[] edited() { return draft.clone(); }
    public boolean owns(int start, int id) {
        for (int i = 0; i < 24; i++) if (value(start+i) == id) return true;
        return false;
    }
    private void setOwned(int start, int id, int preferred, boolean owned) {
        int empty = -1;
        for (int i = 0; i < 24; i++) {
            int cur = value(start+i);
            if (cur == id) {
                if (!owned) draft[start+i] = (byte)255;
                else return;
            }
            if (cur == 255 && (empty < 0 || i == preferred)) empty = i;
        }
        if (owned && empty >= 0) draft[start+empty] = (byte)id;
    }
    public void setOwnedMask(int index, boolean owned) { setOwned(MASKS, 0x32+index, index, owned); }
    public void setOwnedItem(int index, boolean owned) { setOwned(ITEMS, index, index, owned); }
    public void setSword(int tier) {
        if (tier < 0 || tier > 3) throw new IllegalArgumentException();
        draft[0x17a] = (byte)((value(0x17a) & 0xf0) | tier);
    }
    public void setShield(int tier) {
        if (tier < 0 || tier > 2) throw new IllegalArgumentException();
        draft[0x17a] = (byte)((value(0x17a) & 15) | tier << 4);
    }
    public void setMagic(int amt) {
        if (amt < 0 || amt > (value(0x147) != 0 ? 96 : 48)) throw new IllegalArgumentException();
        draft[0x13f] = (byte)amt;
    }
    public int dungeonKeys(int i) { int n = value(0x206+i); return n == 255 ? 0 : n; }
    public void setDungeonKeys(int i, int n) {
        if (i<0 || i>=4 || n<0 || n>9) throw new IllegalArgumentException();
        draft[0x206+i]=(byte)n;
    }
    public void setDungeonItem(int i, int bit, boolean on) {
        if (i<0 || i>=4 || bit<0 || bit>2) throw new IllegalArgumentException();
        int at=0x1fc+i, mask=1<<bit;
        draft[at]=(byte)(on ? value(at)|mask : value(at)&~mask);
    }
    public void setFairies(int i, int n) {
        if (i<0 || i>=4 || n<0 || n>15) throw new IllegalArgumentException();
        draft[0x210+i]=(byte)n;
    }
    public void setTokens(int i,int n) {
        if (i<0 || i>=2 || n<0 || n>30) throw new IllegalArgumentException();
        putWord(0x1210+2*i,n);
    }
    private static int checksum(byte[] data) {
        int crc = 0x1017;
        for (int i = 0; i < data.length; i++) {
            if (i != CRC && i != CRC + 1) crc ^= data[i] & 255;
            for (int bit = 0; bit < 8; bit++) crc = (crc >>> 1) ^ ((crc & 1) == 1 ? 0xa001 : 0);
        }
        return crc;
    }
    public int value(int at) { return draft[at] & 255; }
    public int word(int at) { return value(at) | value(at+1) << 8; }
    private void putWord(int at, int value) { draft[at]=(byte)value; draft[at+1]=(byte)(value >>> 8); }
    public boolean flag(int bit) { return (value(FLAGS + bit / 8) & (1 << (bit % 8))) != 0; }
    public void setQuestFlag(int bit, boolean owned) {
        if ((0x0101f7cf & (1 << bit)) == 0 || bit < 0 || bit >= 32) throw new IllegalArgumentException();
        int at=FLAGS+bit/8, mask=1 << (bit%8);
        draft[at]=(byte)(owned ? value(at)|mask : value(at)&~mask);
    }
    public void setHearts(int hearts) {
        if (hearts < 3 || hearts > 20) throw new IllegalArgumentException();
        putWord(HEARTS, hearts*16);
        putWord(HEALTH, Math.min(word(HEALTH), hearts*16));
    }
    public void setHealth(int quarterHearts) {
        if (quarterHearts < 1 || quarterHearts > word(HEARTS)/4) throw new IllegalArgumentException();
        putWord(HEALTH,quarterHearts*4);
    }
    public int upgrade(boolean bombs) { return (value(0x1f4) >>> (bombs ? 3 : 0)) & 7; }
    public void setUpgrade(boolean bombs, int tier) {
        if (tier < 1 || tier > 3) throw new IllegalArgumentException();
        int shift = bombs ? 3 : 0;
        draft[0x1f4] = (byte)((value(0x1f4) & ~(7 << shift)) | (tier << shift));
        setOwnedItem(bombs ? 6 : 1, true);
        int ammo = bombs ? 0x1be : 0x1b9;
        int capacity = (bombs ? 10 : 20) + tier*10;
        draft[ammo] = (byte)Math.min(value(ammo), capacity);
    }
    public int walletLimit() { return new int[]{99,200,500,999}[(word(0x1f4) >>> 12) & 3]; }
    public void setRupees(int count) {
        if (count < 0 || count > walletLimit()) throw new IllegalArgumentException();
        putWord(RUPEES,count); putWord(0x24,0);
    }
    public void grantMask(int index) {
        if(index<0 || index>=24) throw new IllegalArgumentException();
        draft[MASKS+index]=(byte)(0x32+index);
    }
    public void grantItem(int id) {
        if(id<0 || id>16 || id==5 || id==11) throw new IllegalArgumentException();
        draft[ITEMS+id]=(byte)id;
    }
    public void setBottle(int index,int id) {
        if(index<0 || index>=7 || id<0x12 || id>0x25) throw new IllegalArgumentException();
        draft[BOTTLES+index]=(byte)id;
    }
    public boolean hasCheckpoint() { return checkpoint != null && Files.exists(checkpoint); }
    public boolean changed() { return !Arrays.equals(original,draft); }
    public void commit() throws IOException {
        if (path == null) throw new IOException("Use the active game to apply this edit.");
        if(!changed()) return;
        if(hasCheckpoint()) throw new IOException("This file has a Classic Saving checkpoint.");
        byte[] output=draft.clone();
        int crc=checksum(output);
        output[CRC]=(byte)crc; output[CRC+1]=(byte)(crc >>> 8);
        Path stage=Files.createTempFile(path.getParent(), ".remasked-edit-", ".tmp");
        try {
            try(FileOutputStream stream=new FileOutputStream(stage.toFile())) {
                stream.write(output); stream.getFD().sync();
            }
            if(Files.size(path)!=SIZE || !Arrays.equals(original,Files.readAllBytes(path)) || hasCheckpoint())
                throw new IOException("The save changed. Reopen the editor before applying changes.");
            Files.move(stage,path,StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);
            System.arraycopy(output,0,original,0,SIZE);
            System.arraycopy(output,0,draft,0,SIZE);
        } finally { Files.deleteIfExists(stage); }
    }
}
