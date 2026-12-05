package com.dsrnative.app;

import android.graphics.*;
import android.os.Handler;
import android.util.LruCache;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.concurrent.*;

/** Local item-resource resolver. Never touches inventory, networking, or the renderer.
 * Original artwork is read only from a player's own exported files. */
final class NativeItemResolver {
    static final class Item {
        final String name;
        final Bitmap icon;
        final int color;
        Item(String name,Bitmap icon){this.name=name;this.icon=icon;this.color=dominant(icon);}
    }
    interface Result { void accept(Item item); }
    private final File dir;
    private final Handler ui;
    private final ExecutorService io=Executors.newSingleThreadExecutor();
    private final LruCache<String,Item> cache=new LruCache<>(128);
    private Map<Integer,String[]> catalog;
    private GameItemArchive gameArchive;
    private String gamePath="";
    private final Set<Integer> unresolved=new HashSet<>();
    private final Map<String,Map<Integer,String>> fmgNames=new HashMap<>();
    private volatile boolean closed;
    NativeItemResolver(File dir,Handler ui){this.dir=dir;this.ui=ui;}
    void close(){closed=true;io.shutdownNow();cache.evictAll();}
    static Item fallback(String name,Bitmap bitmap){return new Item(name,bitmap);}
    void resolve(int id,int candidate,Item fallback,Result result){
        if(closed)return;
        String lang=Strings.itemLanguage();
        String key=SettingsMenu.itemGameDirectory()+":"+id+":"+candidate+":"+lang;
        Item cached=cache.get(key);
        if(cached!=null){result.accept(cached);return;}
        try{io.execute(()->{
            if(closed)return;
            Item item;
            try{item=load(id,candidate,lang,fallback);}catch(Exception ex){item=fallback;}
            if(closed)return;
            cache.put(key,item);
            final Item ready=item;
            ui.post(()->{if(!closed)result.accept(ready);});
        });}catch(RejectedExecutionException ignored){}
    }
    private Item load(int code,int candidate,String lang,Item fallback)throws IOException{
        String current=SettingsMenu.itemGameDirectory();
        if(current!=null&&!current.isEmpty()&&!current.equals(gamePath)){
            gamePath=current;gameArchive=new GameItemArchive(new File(current));fmgNames.clear();
        }
        if(catalog==null)catalog=loadCatalog();
        String[] row=catalog.get(code);
        int id=code&0xfffffff,cat=code&0xf0000000;
        String name=fallback.name;
        if(row!=null){
            String selected="pt".equals(lang)&&row.length>2&&!row[2].isEmpty()?row[2]:row[1];
            if(!selected.isEmpty())name=selected;
        }
        // Prefer localized names from a user's unpacked FMG tables, if present.
        String localized=lookupFmgName(cat,id,lang);
        if(localized!=null&&!localized.isEmpty())name=localized;
        // Exact item-category filename always wins over an unverified native candidate.
        File direct=new File(new File(dir,"icons"),String.format(Locale.ROOT,"%08x_%d.png",cat,id));
        Bitmap icon=null;
        if(gameArchive!=null&&candidate>=0)icon=gameArchive.icon(candidate);
        else if(candidate<0&&unresolved.size()<512)android.util.Log.w("ItemResolver","Native icon ID unavailable for "+Integer.toHexString(code));
        if(icon==null)icon=readBitmap(direct);
        // Only trust candidate-based textures with an explicit per-item catalog cross-check.
        if(icon==null&&row!=null&&row.length>3&&!row[3].isEmpty()){
            int verified=Integer.parseInt(row[3]);
            if(verified>=0&&verified<=65535&&(candidate<0||candidate==verified))
                icon=readBitmap(new File(new File(dir,"by_icon"),verified+".png"));
        }
        if((icon==null||name.equals(fallback.name))&&unresolved.size()<512&&unresolved.add(code))
            android.util.Log.i("ItemResolver",String.format(Locale.ROOT,"item=%08x candidate=%d localized=%s originalIcon=%s",code,candidate,!name.equals(fallback.name),icon!=null));
        return new Item(name,icon!=null?icon:fallback.icon);
    }
    // A lightweight, bounded FMG reader for locally unpacked DS1R tables.
    // No archive guessing, network downloads, or asset redistribution.
    private String lookupFmgName(int cat,int id,String lang){
        String type=cat==0?"weapon":cat==0x10000000?"protector":cat==0x20000000?"accessory":cat==0x40000000?"goods":null;
        if(type==null)return null;
        String key=lang+"/"+type;
        Map<Integer,String> table=fmgNames.get(key);
        if(table==null){
            table=gameArchive==null?new HashMap<>():readFmgBytes(gameArchive.names(lang,type));
            if(table.isEmpty())table=readFmg(new File(new File(new File(dir,"fmg"),lang),type+".fmg"));
            fmgNames.put(key,table);
        }
        return table.get(id);
    }
    private static Map<Integer,String> readFmg(File file){
        if(!file.isFile()||file.length()<28||file.length()>8*1024*1024)return new HashMap<>();
        try(RandomAccessFile in=new RandomAccessFile(file,"r")){
            byte[] raw=new byte[(int)in.length()];in.readFully(raw);return readFmgBytes(raw);
        }catch(IOException|RuntimeException ignored){return new HashMap<>();}
    }
    private static Map<Integer,String> readFmgBytes(byte[] raw){
        Map<Integer,String> out=new HashMap<>();
        if(raw==null||raw.length<28||raw.length>8*1024*1024)return out;
        try{
            // DS1/DS1R FMG version 1: 32-bit offsets and grouped string IDs.
            if(raw[0]!=0||(raw[1]!=0&&raw[1]!=1)||raw[2]!=1||raw[3]!=0)return out;
            java.nio.ByteOrder order=raw[1]==1?java.nio.ByteOrder.BIG_ENDIAN:java.nio.ByteOrder.LITTLE_ENDIAN;
            java.nio.ByteBuffer b=java.nio.ByteBuffer.wrap(raw).order(order);
            int groups=b.getInt(12),strings=b.getInt(16),offsets=b.getInt(20);
            if(groups<0||groups>16000||strings<0||strings>32000||offsets<28||28L+groups*12L>offsets||offsets+strings*4L>raw.length)return out;
            java.nio.charset.Charset encoding=order==java.nio.ByteOrder.BIG_ENDIAN?StandardCharsets.UTF_16BE:StandardCharsets.UTF_16LE;
            for(int i=0;i<groups;i++){
                int pos=28+i*12,firstIndex=b.getInt(pos),first=b.getInt(pos+4),last=b.getInt(pos+8);
                long n=(long)last-first+1;
                if(firstIndex<0||first<0||n<=0||n>strings||firstIndex+n>strings)return new HashMap<>();
                for(int j=0;j<n&&out.size()<16000;j++){
                    int start=b.getInt(offsets+(firstIndex+j)*4);
                    if(start==0)continue;
                    if(start<offsets+strings*4L||start>=raw.length-1||(start&1)!=0)continue;
                    int end=start;
                    while(end+1<raw.length&&end-start<=512&&(raw[end]!=0||raw[end+1]!=0))end+=2;
                    if(end+1>=raw.length||end-start>512||end==start)continue;
                    String value=new String(raw,start,end-start,encoding).trim();
                    if(!value.isEmpty())out.put(first+j,value);
                }
            }
        }catch(RuntimeException ignored){out.clear();}
        return out;
    }
    private Map<Integer,String[]> loadCatalog()throws IOException{
        Map<Integer,String[]> result=new HashMap<>();
        File file=new File(dir,"items.tsv");
        if(!file.isFile()||file.length()>2*1024*1024)return result;
        try(BufferedReader in=new BufferedReader(new InputStreamReader(new FileInputStream(file),StandardCharsets.UTF_8))){
            String line;while((line=in.readLine())!=null&&result.size()<16000){
                if(line.startsWith("#")||line.length()>512)continue;
                String[] fields=line.split("\t",-1);
                if(fields.length<2||fields.length>4)continue;
                try{int id=(int)Long.parseLong(fields[0],16);result.put(id,fields);}catch(NumberFormatException ignored){}
            }
        }
        return result;
    }
    private static Bitmap readBitmap(File file){
        if(!file.isFile()||file.length()>4*1024*1024)return null;
        BitmapFactory.Options opts=new BitmapFactory.Options();opts.inJustDecodeBounds=true;
        BitmapFactory.decodeFile(file.getPath(),opts);
        if(opts.outWidth<=0||opts.outHeight<=0||opts.outWidth>2048||opts.outHeight>2048)return null;
        int sample=1;
        while(Math.max(opts.outWidth,opts.outHeight)/sample>128)sample*=2;
        opts.inJustDecodeBounds=false;opts.inSampleSize=sample;opts.inPreferredConfig=Bitmap.Config.ARGB_8888;
        Bitmap b=BitmapFactory.decodeFile(file.getPath(),opts);
        if(b==null)return null;
        float scale=Math.min(1f,64f/Math.max(b.getWidth(),b.getHeight()));
        if(scale<1)b=Bitmap.createScaledBitmap(b,Math.max(1,Math.round(b.getWidth()*scale)),Math.max(1,Math.round(b.getHeight()*scale)),true);
        if(b.getWidth()==b.getHeight())return b;
        Bitmap square=Bitmap.createBitmap(64,64,Bitmap.Config.ARGB_8888);
        Canvas c=new Canvas(square);c.drawBitmap(b,(64-b.getWidth())/2f,(64-b.getHeight())/2f,null);return square;
    }
    // Weighted RGB histogram, ignoring transparent pixels. Use the average of the winning color cluster.
    static int dominant(Bitmap icon){
        int[] count=new int[512],rr=new int[512],gg=new int[512],bb=new int[512];
        int w=icon.getWidth(),h=icon.getHeight();int[] pixels=new int[w*h];icon.getPixels(pixels,0,w,0,0,w,h);
        for(int p:pixels){
            int a=Color.alpha(p);if(a<64)continue;
            int r=Color.red(p),g=Color.green(p),b=Color.blue(p);
            int index=(r>>5)*64+(g>>5)*8+(b>>5),weight=a;
            count[index]+=weight;rr[index]+=r*weight;gg[index]+=g*weight;bb[index]+=b*weight;
        }
        int best=0;for(int i=1;i<count.length;i++)if(count[i]>count[best])best=i;
        if(count[best]==0)return 0xffb4a78c;
        return Color.rgb(rr[best]/count[best],gg[best]/count[best],bb[best]/count[best]);
    }
    static int alpha(int c,int a){return (c&0xffffff)|(a<<24);}
    static int readable(int color){
        int r=Color.red(color),g=Color.green(color),b=Color.blue(color);
        // Lighten for contrast but retain the item's hue.
        return Color.rgb((r*35+255*65)/100,(g*35+250*65)/100,(b*35+240*65)/100);
    }
    static Shader shade(int color,int width){
        int r=Color.red(color),g=Color.green(color),b=Color.blue(color);
        int dark=Color.rgb(r*26/100,g*26/100,b*26/100);
        return new LinearGradient(0,0,Math.max(1,width),0,
            new int[]{alpha(dark,0),alpha(dark,225),alpha(dark,205)},new float[]{0,.22f,1},Shader.TileMode.CLAMP);
    }
}
