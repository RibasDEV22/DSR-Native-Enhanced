package com.dsrnative.app;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.util.Arrays;

public final class SaveReaderTest {
    private static final int B = 0x2C0, BLOCK = 0x60010;
    private static void put(byte[] a,int p,long x) {
        for(int i=0;i<4;i++) a[p+i]=(byte)(x >>> (8*i));
    }
    private static void sign(byte[] a,int p) throws Exception {
        MessageDigest m=MessageDigest.getInstance("MD5");
        m.update(a,p+16,0x60000);
        System.arraycopy(m.digest(),0,a,p,16);
    }
    private static void check(boolean ok,String message) {
        if(!ok) throw new AssertionError(message);
    }
    public static void main(String[] args) throws Exception {
        byte[] a=new byte[B+11*BLOCK];
        System.arraycopy("BND4".getBytes(StandardCharsets.US_ASCII),0,a,0,4);
        put(a,0xC,11);
        for(int i=0;i<11;i++) {
            int p=B+i*BLOCK;
            put(a,0x50+i*0x20,p);
            sign(a,p);
        }
        check(SaveReader.parse(a).status==SaveReader.Status.EMPTY,"empty");
        int p=B+BLOCK;
        put(a,p+0x378,0x800); put(a,p+0xEC,84); put(a,p+0xF0,48250);
        put(a,p+0x9C,30); put(a,p+0xE0,12);
        byte[] name="Solaire".getBytes(StandardCharsets.UTF_16LE);
        System.arraycopy(name,0,a,p+0x104,name.length);
        // Real Switch saves can contain non-text padding after the first UTF-16 terminator.
        a[p+0x104+name.length+2]=(byte)0xFF;
        a[p+0x12A]=1; a[p+0x16F]=3; sign(a,p);
        int p2=B+9*BLOCK;
        put(a,p2+0x378,0x800); put(a,p2+0xEC,12); sign(a,p2);
        // System slot must never appear as a character.
        int sys=B+10*BLOCK;
        put(a,sys+0x378,0x800); put(a,sys+0xEC,99); sign(a,sys);
        SaveReader.Result r=SaveReader.parse(a);
        check(r.status==SaveReader.Status.OK && r.profiles.size()==2,"multiple slots");
        SaveReader.Profile c=r.profiles.get(0);
        check(c.slot==2 && c.level==84 && c.souls==48250 && c.attributes()[0]==30,"stats");
        check("Solaire".equals(c.characterName) && c.humanity==12 && c.covenant==3 && c.characterClass==1,"candidate metadata");
        check(r.profiles.get(1).slot==10 && r.profiles.get(1).characterName==null,"empty name");
        check(r.profiles.get(1).covenant==0,"no covenant");
        byte[] bad=a.clone(); bad[p+0xF0]^=1;
        r=SaveReader.parse(bad);
        check(r.profiles.size()==1 && r.invalidSlots==1,"corrupt slot omitted");
        byte[] truncated=Arrays.copyOf(a,B+BLOCK/2);
        check(SaveReader.parse(truncated).status!=SaveReader.Status.OK,"truncated");
        byte[] malformed=a.clone(); put(malformed,0x70,0xFFFFFFFFL);
        check(SaveReader.parse(malformed).invalidSlots==1,"bad offset");
        check(SaveReader.parse(new byte[64]).status==SaveReader.Status.UNSUPPORTED,"magic");
        byte[] duplicate=a.clone(); put(duplicate,0x70,B);
        check(SaveReader.parse(duplicate).invalidSlots==1,"duplicate slot");
        File dir=Files.createTempDirectory("dsr-profile-dir-").toFile();
        File alt=new File(dir,"draks0005.SL2");
        File observed=new File(dir,"actual.sl2");
        try {
            Files.write(alt.toPath(),a);
            check(SaveReader.locate(dir,null).equals(alt),"case-insensitive location");
            Files.write(observed.toPath(),a);
            check(SaveReader.locate(dir,observed).equals(observed),"prefer opened path");
            check(SaveReader.fromNative(a).profiles.size()==2,"native snapshot parser");
            check(SaveReader.fromNative(new byte[0]).status==SaveReader.Status.CHANGING,"native changed");
        } finally {
            Files.deleteIfExists(alt.toPath()); Files.deleteIfExists(observed.toPath()); Files.deleteIfExists(dir.toPath());
        }
        File file=File.createTempFile("dsr-profile-", ".sl2");
        try {
            Files.write(file.toPath(),a);
            SaveReader reader=new SaveReader();
            SaveReader.Result first=reader.read(file,false);
            check(first==reader.read(file,false),"cache");
            check(first!=reader.read(file,true),"forced refresh");
            check(Arrays.equals(a,Files.readAllBytes(file.toPath())),"read only");
            Files.write(file.toPath(),truncated);
            check(reader.read(file,false).status!=SaveReader.Status.OK,"cache invalidation");
        } finally { Files.deleteIfExists(file.toPath()); }
        System.out.println("SaveReader synthetic tests passed");
    }
}
