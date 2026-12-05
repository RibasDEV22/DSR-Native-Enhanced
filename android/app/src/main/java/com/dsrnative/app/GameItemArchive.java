package com.dsrnative.app;

import android.graphics.Bitmap;
import android.graphics.Color;
import android.util.Log;
import java.io.*;
import java.nio.*;
import java.nio.charset.*;
import java.util.*;
import java.util.zip.Inflater;

/** Read-only, on-demand access to installed Switch RomFS assets.
 * Formats are bounded and rejected rather than guessing unsupported textures.
 * Used only from NativeItemResolver's worker. No archive is extracted to disk. */
final class GameItemArchive {
    private static final int LIMIT=48*1024*1024;
    private final File dir;
    private final Map<Integer,Slice> index=new HashMap<>();
    private final Map<Integer,Region> regions=new HashMap<>();
    private final Map<String,String> atlasFiles=new HashMap<>();
    private final Set<String> checkedAtlases=new HashSet<>();
    private String cachedAtlasPath="";
    private byte[] cachedAtlas;
    private final Set<Integer> missingIds=new HashSet<>();
    private final Set<String> misses=new HashSet<>();
    private final Map<String,byte[]> nameBundles=new HashMap<>();
    private boolean indexed,layoutLoaded;
    private String nativeNames="";
    private final List<String> nativeAtlases=new ArrayList<>();
    void setNativeTextureNames(String names){
        if(names==null||names.isEmpty()||names.equals(nativeNames))return;
        nativeNames=names;nativeAtlases.clear();misses.clear();
        for(String n:names.split("\\n"))if(n.matches("[A-Za-z0-9_-]{1,64}"))nativeAtlases.add(n.toLowerCase(Locale.ROOT));
        Log.i("ItemArchive","Native TPF resource names="+nativeAtlases);
    }
    private static final class Slice {final File file;final long offset;final int size;Slice(File f,long o,int s){file=f;offset=o;size=s;}}
    private static final class Region {final String texture,path;final int x,y,w,h,orientation;Region(String t,String path,int x,int y,int w,int h,int o){texture=t;this.path=path;this.x=x;this.y=y;this.w=w;this.h=h;orientation=o;}}
    GameItemArchive(File dir){this.dir=dir;}
    private static ByteBuffer le(byte[] b){return ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN);}
    private static boolean fits(long off,long count,long end){return off>=0&&count>=0&&off<=end&&count<=end-off;}
    private static String tag(byte[] b,int at,int n){return fits(at,n,b.length)?new String(b,at,n,StandardCharsets.US_ASCII):"";}
    private static String zstr(byte[] b,int at,int end,boolean wide,Charset charset){
        if(at<0||at>=end||end>b.length)return "";
        int e=at,step=wide?2:1;
        while(e+step<=end&&e-at<1024){
            if(b[e]==0&&(!wide||b[e+1]==0))return new String(b,at,e-at,charset);
            e+=step;
        }
        return "";
    }
    static int hash(String path){
        String p=path.replace('\\','/').toLowerCase(Locale.ROOT);
        if(!p.startsWith("/"))p="/"+p;
        int h=0;for(int i=0;i<p.length();i++)h=h*37+p.charAt(i);return h;
    }
    private void index(){
        if(indexed)return;indexed=true;
        for(int i=0;i<2;i++){
            File header=new File(dir,"dvdbnd"+i+".bhd5"),data=new File(dir,"dvdbnd"+i+".bdt");
            if(!header.isFile()||!data.isFile()||header.length()<32||header.length()>32*1024*1024)continue;
            try(RandomAccessFile in=new RandomAccessFile(header,"r")){
                byte[] raw=new byte[(int)in.length()];in.readFully(raw);ByteBuffer b=le(raw);
                if(!tag(raw,0,4).equals("BHD5")||(raw[4]&255)!=255||b.getInt(8)!=1)continue;
                int count=b.getInt(16);long table=b.getLong(24);
                if(count<0||count>100000||!fits(table,count*16L,raw.length))continue;
                for(int k=0;k<count;k++){
                    int p=(int)table+k*16,n=b.getInt(p);long start=b.getLong(p+8);
                    if(n<0||n>100000||!fits(start,n*16L,raw.length))continue;
                    for(int j=0;j<n&&index.size()<200000;j++){
                        int at=(int)start+j*16,h=b.getInt(at),size=b.getInt(at+4);long offset=b.getLong(at+8);
                        if(size>0&&fits(offset,size,data.length()))index.putIfAbsent(h,new Slice(data,offset,size));
                    }
                }
            }catch(IOException|RuntimeException ex){Log.w("ItemArchive","Index unavailable "+i,ex);}
        }
        Log.i("ItemArchive","RomFS index entries="+index.size());
    }
    private byte[] resource(String path){
        try{
            File local=new File(dir,path);
            if(local.isFile()&&local.length()>0&&local.length()<=LIMIT){
                try(RandomAccessFile in=new RandomAccessFile(local,"r")){byte[] b=new byte[(int)in.length()];in.readFully(b);return unpack(b);}
            }
            index();Slice slice=index.get(hash(path));
            if(slice==null||slice.size>LIMIT)return null;
            try(RandomAccessFile in=new RandomAccessFile(slice.file,"r")){
                byte[] b=new byte[slice.size];in.seek(slice.offset);in.readFully(b);return unpack(b);
            }
        }catch(IOException|RuntimeException e){return null;}
    }
    private static byte[] unpack(byte[] b){
        if(!tag(b,0,4).equals("DCX\0"))return b;
        if(b.length<76||!tag(b,40,4).equals("DFLT")||!tag(b,24,4).equals("DCS\0"))return null;
        ByteBuffer be=ByteBuffer.wrap(b).order(ByteOrder.BIG_ENDIAN);int expected=be.getInt(28),packed=be.getInt(32);
        if(expected<=0||expected>LIMIT||packed<=0||!fits(76,packed,b.length))return null;
        return inflate(b,76,packed,expected);
    }
    private static byte[] inflate(byte[] b,int start,int len,int expected){
        if(expected<=0||expected>LIMIT||!fits(start,len,b.length))return null;
        Inflater inf=new Inflater();
        try{inf.setInput(b,start,len);byte[] out=new byte[expected];int at=0;
            while(at<out.length&&!inf.finished()){int n=inf.inflate(out,at,out.length-at);if(n<=0)break;at+=n;}
            return at==expected&&inf.finished()?out:null;
        }catch(java.util.zip.DataFormatException e){return null;}finally{inf.end();}
    }
    private static String language(String lang){
        switch(lang){case "pt":return "PORTUGUESE";case "fr":return "FRENCH";case "de":return "GERMAN";case "it":return "ITALIAN";case "es":return "SPANISH";case "ru":return "RUSSIAN";case "ja":return "JAPANESE";case "ko":return "KOREAN";case "zh-CN":return "SCHINESE";case "zh-TW":return "TCHINESE";default:return "ENGLISH";}
    }
    byte[] names(String lang,String type){
        try{
            byte[] raw=nameBundles.get(lang);
            if(raw==null){
                raw=resource("msg/"+language(lang)+"/item.msgbnd.dcx");
                if(raw==null)return null;
                if(nameBundles.size()>=2)nameBundles.clear();nameBundles.put(lang,raw);
            }
            if(!tag(raw,0,4).equals("BND3")||raw.length<32||(raw[13]&255)!=0)return null;
            int fmt=raw[12]&255;if(fmt!=0x5c&&fmt!=0x7c)return null;
            ByteBuffer b=le(raw);int n=b.getInt(16);
            if(n<0||n>4096||!fits(32,n*28L,raw.length))return null;
            for(int i=0;i<n;i++){
                int p=32+i*28,size=b.getInt(p+4);long off=b.getLong(p+8);int name=b.getInt(p+20),full=b.getInt(p+24);
                String path=zstr(raw,name,raw.length,false,Charset.forName("Shift_JIS")).replace('\\','/').toLowerCase(Locale.ROOT);
                String file=path.substring(path.lastIndexOf('/')+1);
                boolean match=false;
                switch(type){
                    case "goods":match=file.equals("アイテム名.fmg")||file.equals("goodsname.fmg")||file.equals("goodsnames.fmg")||file.equals("item_name_.fmg");break;
                    case "weapon":match=file.equals("武器名.fmg")||file.equals("weaponname.fmg")||file.equals("weaponnames.fmg");break;
                    case "protector":match=file.equals("防具名.fmg")||file.equals("armorname.fmg")||file.equals("armornames.fmg");break;
                    case "accessory":match=file.equals("アクセサリ名.fmg")||file.equals("ringname.fmg")||file.equals("ringnames.fmg");break;
                }
                if(!match||size<=0||size>8*1024*1024||!fits(off,size,raw.length))continue;
                byte[] f=Arrays.copyOfRange(raw,(int)off,(int)off+size);
                if(tag(f,0,4).equals("DCX\0"))return unpack(f);
                if(f.length>=4&&f[0]==0&&f[2]==1)return f;
                if(full>0&&full<=8*1024*1024)return inflate(f,0,f.length,full);
            }
        }catch(RuntimeException ex){Log.w("ItemArchive","Name bundle rejected",ex);}
        return null;
    }
    private static final class Block{final int start,size,count;Block(int s,int z,int n){start=s;size=z;count=n;}}
    private void layout(){
        if(layoutLoaded)return;layoutLoaded=true;
        byte[] raw=resource("menu/menu.drb");if(raw==null)raw=resource("menu/menu.drb.dcx");
        if(raw==null||!tag(raw,0,4).equals("DRB\0")){Log.w("ItemArchive","DRB missing or unsupported: "+(raw==null?"not found":tag(raw,0,4)));return;}
        try{
            ByteBuffer b=le(raw);Map<String,Block> blocks=new HashMap<>();
            for(int p=0;p+16<=raw.length;){
                String key=tag(raw,p,4);int size=b.getInt(p+4),count=b.getInt(p+8);
                if(size<0||!fits(p+16,size,raw.length))return;
                blocks.put(key,new Block(p+16,size,count));p+=16+size;
                if(key.equals("END\0"))break;
            }
            Block str=blocks.get("STR\0"),tex=blocks.get("TEXI"),shap=blocks.get("SHAP"),shpr=blocks.get("SHPR"),dlgo=blocks.get("DLGO");
            if(str==null||tex==null||shap==null||shpr==null||dlgo==null||
                tex.count<=0||tex.count>4096||tex.count*8L>tex.size||
                shap.count<0||shap.count>100000||shap.count*8L>shap.size||
                dlgo.count<0||dlgo.count>100000||dlgo.count*32L>dlgo.size)return;
            int stride=textureStride(raw,b,str,tex);
            if(stride==0){Log.w("ItemArchive","TEXI layout unsupported count="+tex.count+" size="+tex.size);return;}
            int found=0,bad=0;
            TreeSet<Integer> offsets=new TreeSet<>();
            for(int i=0;i<shap.count;i++)offsets.add(b.getInt(shap.start+i*8+4));
            for(int i=0;i<dlgo.count;i++){
                int p=dlgo.start+i*32;String name=str(raw,str,b.getInt(p));
                if(!name.matches("EquIcon_[0-9]{1,6}"))continue;
                found++;
                int id=Integer.parseInt(name.substring(8)),s=b.getInt(p+4);
                if(!fits(s,8,shap.size)||s%8!=0||!str(raw,str,b.getInt(shap.start+s)).equals("Sprite"))continue;
                int off=b.getInt(shap.start+s+4);Integer next=offsets.higher(off);int span=(next==null?shpr.size:next)-off;
                // Remastered uses a 16-byte base; PTDE uses 8. Allow padding at record ends.
                Region region=null;
                if(span>=36)region=sprite(raw,b,str,tex,stride,shpr,off,16,span);
                if(region==null&&span>=28&&span<36)region=sprite(raw,b,str,tex,stride,shpr,off,8,span);
                if(region!=null)regions.put(id,region);else bad++;
            }
            Log.i("ItemArchive","DRB icon regions="+regions.size()+" found="+found+" rejected="+bad+" TEXI stride="+stride);
        }catch(RuntimeException e){regions.clear();Log.w("ItemArchive","DRB rejected",e);}
    }
    private static int textureStride(byte[] raw,ByteBuffer b,Block str,Block tex){
        for(int stride:new int[]{16,8}){
            if(tex.count*stride>tex.size||tex.size-tex.count*stride>=16)continue;
            boolean valid=true;
            for(int i=0;i<tex.count;i++){
                int p=tex.start+i*stride;
                if(str(raw,str,b.getInt(p)).isEmpty()){valid=false;break;}
                if(stride==16&&(b.getInt(p+8)!=0||b.getInt(p+12)!=0)){valid=false;break;}
            }
            if(valid)return stride;
        }
        return 0;
    }
    private static Region sprite(byte[] raw,ByteBuffer b,Block str,Block tex,int stride,Block shpr,int off,int base,int span){
        if(span<base+20||!fits(off,base+20,shpr.size))return null;
        int p=shpr.start+off+base;
        int x=b.getShort(p),y=b.getShort(p+2),right=b.getShort(p+4),bottom=b.getShort(p+6),t=b.getShort(p+8),orient=raw[p+10]&255;
        if(t<0||t>=tex.count||x<0||y<0||right<=x||bottom<=y||right-x>512||bottom-y>512||orient>3)return null;
        int tp=tex.start+t*stride;
        String texture=str(raw,str,b.getInt(tp)),path=str(raw,str,b.getInt(tp+4));
        return texture.isEmpty()?null:new Region(texture,path,x,y,right-x,bottom-y,orient);
    }
    private static String str(byte[] raw,Block block,int off){
        return off>=0&&off<block.size&&off%2==0?zstr(raw,block.start+off,block.start+block.size,true,StandardCharsets.UTF_16LE):"";
    }
    private static String textureKey(String value){
        String s=value.replace('\\','/').toLowerCase(Locale.ROOT);
        s=s.substring(s.lastIndexOf('/')+1);
        if(s.endsWith(".dds")||s.endsWith(".tga")||s.endsWith(".png"))s=s.substring(0,s.length()-4);
        return s;
    }
    private boolean exists(String path){index();return new File(dir,path).isFile()||index.containsKey(hash(path));}
    private List<String> atlasPaths(Region region){
        LinkedHashSet<String> paths=new LinkedHashSet<>();
        String path=region.path.replace('\\','/').toLowerCase(Locale.ROOT);
        int menu=path.lastIndexOf("/menu/");
        if(menu>=0)path=path.substring(menu+1);
        if(path.startsWith("menu/")&&path.matches("menu/[a-z0-9_.-]+\\.tpf(\\.dcx)?")){
            paths.add(path);paths.add(path.endsWith(".dcx")?path.substring(0,path.length()-4):path+".dcx");
        }
        // Prefer the resource basenames read from the Switch executable itself.
        for(String n:nativeAtlases)for(String prefix:new String[]{"menutexture/","menu/","menu/texture/","menu/menutexture/","menu/tex/",""}){
            paths.add(prefix+n+".tpf");paths.add(prefix+n+".tpf.dcx");
        }
        // Legacy numbered TPF paths remain a fallback for extracted layouts.
        for(int i=0;i<64;i++)for(String n:new String[]{Integer.toString(i),String.format(Locale.ROOT,"%02d",i)}){
            paths.add("menu/menu_"+n+".tpf.dcx");paths.add("menu/menu_"+n+".tpf");
        }
        paths.add("menu/menu.tpf.dcx");paths.add("menu/menu.tpf");
        ArrayList<String> found=new ArrayList<>();for(String p:paths)if(exists(p))found.add(p);
        return found;
    }
    Bitmap icon(int id){
        try{
            layout();Region region=regions.get(id);
            if(region==null){if(missingIds.size()<256&&missingIds.add(id))Log.w("ItemArchive","No DRB region for iconId="+id+" indexed="+regions.size());return null;}
            String key=textureKey(region.texture);
            if(misses.contains(key))return null;
            String hint=atlasFiles.get(key);
            if(hint!=null){Bitmap b=atlas(hint,region);if(b!=null)return b;}
            List<String> paths=atlasPaths(region);
            for(String p:paths){
                if(p.equals(hint))continue;
                Bitmap b=atlas(p,region);if(b!=null){atlasFiles.put(key,p);Log.i("ItemArchive","Original icon "+id+" texture="+key+" file="+p);return b;}
            }
            misses.add(key);Log.w("ItemArchive","No supported texture atlas for "+key+" icon="+id+" paths="+paths+" region="+region.x+","+region.y+","+region.w+","+region.h+" source="+region.path);
        }catch(RuntimeException e){Log.w("ItemArchive","Icon rejected "+id,e);}
        return null;
    }
    private Bitmap atlas(String path,Region region){
        byte[] raw;
        if(path.equals(cachedAtlasPath))raw=cachedAtlas;
        else{
            cachedAtlas=null;cachedAtlasPath="";
            raw=resource(path);
            if(raw!=null&&raw.length<=24*1024*1024){cachedAtlas=raw;cachedAtlasPath=path;}
        }
        boolean log=checkedAtlases.add(path);
        if(raw==null||!tag(raw,0,4).equals("TPF\0")||raw.length<36){
            if(log)Log.w("ItemArchive","TPF unavailable "+path+" magic="+(raw==null?"null":tag(raw,0,4)));
            return null;
        }
        ByteBuffer b=le(raw);int n=b.getInt(8),platform=raw[12]&255,encoding=raw[14]&255;
        if((platform!=0&&platform!=4&&platform!=67)||n<=0||n>4096||encoding>2){if(log)Log.w("ItemArchive","TPF header unsupported "+path+" platform="+platform+" count="+n);return null;}
        if(log)Log.i("ItemArchive","TPF "+path+" count="+n+" platform="+platform+" encoding="+encoding);
        int p=16;
        for(int i=0;i<n;i++){
            if(!fits(p,20,raw.length))return null;
            int off=b.getInt(p),size=b.getInt(p+4),flags=raw[p+11]&255,name=b.getInt(p+12),extra=b.getInt(p+16);
            if(!fits(off,size,raw.length)||name<0||name>=raw.length||(extra!=0&&extra!=1))return null;
            String t=zstr(raw,name,raw.length,encoding==1,encoding==1?StandardCharsets.UTF_16LE:Charset.forName("Shift_JIS"));
            if(textureKey(t).equals(textureKey(region.texture))||(!region.path.isEmpty()&&textureKey(t).equals(textureKey(region.path)))){
                Bitmap out=null;
                if(flags<=1||flags==128)out=decodeDDS(raw,off,size,region);
                else if(flags==2||flags==3){
                    byte[] un=unpack(Arrays.copyOfRange(raw,off,off+size));
                    if(un!=null)out=decodeDDS(un,0,un.length,region);
                }
                if(out!=null)return out;
                Log.w("ItemArchive","Texture matched but decode rejected "+t+" file="+path+" flags="+flags+" magic="+tag(raw,off,4)+" format="+tag(raw,off+84,4)+" bytes="+size);
            }
            p+=20;
            if(extra==1){
                if(!fits(p,8,raw.length))return null;
                int len=b.getInt(p+4);
                if(len<0||len%4!=0||!fits(p+8,len,raw.length))return null;
                p+=8+len;
            }
        }
        return null;
    }
    // Decode only the requested rectangle (no full-atlas Bitmap allocation).
    private static Bitmap decodeDDS(byte[] raw,int off,int size,Region r){
        if(size<128||!tag(raw,off,4).equals("DDS "))return null;
        ByteBuffer b=le(raw);if(b.getInt(off+4)!=124)return null;
        int h=b.getInt(off+12),w=b.getInt(off+16),pf=b.getInt(off+76);
        if(pf!=32||w<=0||h<=0||w>8192||h>8192||!fits(r.x,r.w,w)||!fits(r.y,r.h,h))return null;
        String cc=tag(raw,off+84,4);int start=off+128,kind=cc.equals("DXT1")?1:cc.equals("DXT3")?2:cc.equals("DXT5")?3:0;
        if(cc.equals("DX10")&&size>=148){int fmt=b.getInt(off+128);start+=20;
            if(fmt==71||fmt==72)kind=1;else if(fmt==74||fmt==75)kind=2;else if(fmt==77||fmt==78)kind=3;else return null;
        }
        if(kind==0){
            int rgbBits=b.getInt(off+88),flags=b.getInt(off+80);
            if((flags&0x40)!=0&&(rgbBits==24||rgbBits==32)){
                int pitch=(b.getInt(off+8)&8)!=0?b.getInt(off+20):w*(rgbBits/8);
                if(pitch<w*(rgbBits/8)||!fits(start-off,(long)pitch*h,size))return null;
                int[] pixels=new int[r.w*r.h];
                int rm=b.getInt(off+92),gm=b.getInt(off+96),bm=b.getInt(off+100),am=b.getInt(off+104);
                if(rm==0||gm==0||bm==0)return null;
                for(int y=0;y<r.h;y++)for(int x=0;x<r.w;x++){
                    int at=start+(r.y+y)*pitch+(r.x+x)*(rgbBits/8),v=0;
                    for(int k=0;k<rgbBits/8;k++)v|=(raw[at+k]&255)<<(8*k);
                    pixels[y*r.w+x]=Color.argb(am==0?255:channel(v,am),channel(v,rm),channel(v,gm),channel(v,bm));
                }
                return finish(pixels,r);
            }
            return null;
        }
        int bytes=kind==1?8:16,bw=(w+3)/4,bh=(h+3)/4;
        if(!fits(start-off,(long)bw*bh*bytes,size))return null;
        int[] pixels=new int[r.w*r.h],colors=new int[4],alpha=new int[8];
        for(int by=r.y/4;by<=(r.y+r.h-1)/4;by++)for(int bx=r.x/4;bx<=(r.x+r.w-1)/4;bx++){
            int block=start+(by*bw+bx)*bytes,c=block+(kind==1?0:8);
            int c0=b.getShort(c)&65535,c1=b.getShort(c+2)&65535,selectors=b.getInt(c+4);
            colors[0]=rgb565(c0);colors[1]=rgb565(c1);
            boolean four=kind!=1||c0>c1;
            colors[2]=mix(colors[0],colors[1],four?2:1,four?1:1);
            colors[3]=four?mix(colors[0],colors[1],1,2):0;
            long abits=0;
            if(kind==2)abits=b.getLong(block);
            if(kind==3){
                alpha[0]=raw[block]&255;alpha[1]=raw[block+1]&255;
                if(alpha[0]>alpha[1])for(int i=1;i<=6;i++)alpha[i+1]=((7-i)*alpha[0]+i*alpha[1])/7;
                else{for(int i=1;i<=4;i++)alpha[i+1]=((5-i)*alpha[0]+i*alpha[1])/5;alpha[6]=0;alpha[7]=255;}
                for(int i=0;i<6;i++)abits|=(long)(raw[block+2+i]&255)<<(8*i);
            }
            for(int j=0;j<16;j++){
                int x=bx*4+j%4-r.x,y=by*4+j/4-r.y;if(x<0||y<0||x>=r.w||y>=r.h)continue;
                int color=colors[(selectors>>>(2*j))&3];
                int a=kind==2?(int)((abits>>>(4*j))&15)*17:kind==3?alpha[(int)((abits>>>(3*j))&7)]:Color.alpha(color);
                pixels[y*r.w+x]=(color&0xffffff)|(a<<24);
            }
        }
        return finish(pixels,r);
    }
    private static int channel(int v,int mask){int shift=Integer.numberOfTrailingZeros(mask);long max=Integer.toUnsignedLong(mask>>>shift);return max==0?0:(int)(Integer.toUnsignedLong((v&mask)>>>shift)*255/max);}
    private static Bitmap finish(int[] pixels,Region r){
        // Preserve the original atlas region, including simple horizontal/vertical flips.
        if(r.orientation!=0){int[] copy=pixels.clone();for(int y=0;y<r.h;y++)for(int x=0;x<r.w;x++)pixels[y*r.w+x]=copy[((r.orientation&2)!=0?r.h-1-y:y)*r.w+((r.orientation&1)!=0?r.w-1-x:x)];}
        Bitmap icon=Bitmap.createBitmap(pixels,r.w,r.h,Bitmap.Config.ARGB_8888);
        float scale=Math.min(1f,64f/Math.max(r.w,r.h));int sw=Math.max(1,Math.round(r.w*scale)),sh=Math.max(1,Math.round(r.h*scale));
        Bitmap small=Bitmap.createScaledBitmap(icon,sw,sh,true);
        Bitmap square=Bitmap.createBitmap(64,64,Bitmap.Config.ARGB_8888);
        new android.graphics.Canvas(square).drawBitmap(small,(64-sw)/2f,(64-sh)/2f,null);
        return square;
    }
    private static int rgb565(int v){return Color.rgb(((v>>11)&31)*255/31,((v>>5)&63)*255/63,(v&31)*255/31);}
    private static int mix(int a,int b,int x,int y){return Color.rgb((Color.red(a)*x+Color.red(b)*y)/(x+y),(Color.green(a)*x+Color.green(b)*y)/(x+y),(Color.blue(a)*x+Color.blue(b)*y)/(x+y));}
}
