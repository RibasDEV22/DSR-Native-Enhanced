package com.dsrnative.app;

import android.graphics.*;
import android.graphics.drawable.BitmapDrawable;
import android.util.LruCache;
import android.widget.TextView;

/** Small original monochrome vector glyphs. Rasterized once per size;
 * each view owns its drawable state while sharing immutable pixel data. */
final class MenuIcons {
    private static final LruCache<String,Bitmap> CACHE=new LruCache<String,Bitmap>(256*1024){
        @Override protected int sizeOf(String key,Bitmap b){return b.getAllocationByteCount();}
    };
    private MenuIcons(){}
    static void apply(TextView view,String id){
        int px=Math.max(12,Math.min(96,Math.round(18*view.getResources().getDisplayMetrics().density)));
        Bitmap image=bitmap(id,px);
        BitmapDrawable drawable=new BitmapDrawable(view.getResources(),image);
        drawable.setBounds(0,0,px,px);
        view.setCompoundDrawablesRelative(drawable,null,null,null);
        view.setCompoundDrawablePadding(Math.round(6*view.getResources().getDisplayMetrics().density));
        view.setCompoundDrawableTintList(view.getTextColors());
    }
    private static synchronized Bitmap bitmap(String id,int px){
        String key=id+":"+px;
        Bitmap b=CACHE.get(key);if(b!=null)return b;
        b=Bitmap.createBitmap(px,px,Bitmap.Config.ARGB_8888);
        Canvas c=new Canvas(b);c.scale(px/24f,px/24f);
        Paint p=new Paint(Paint.ANTI_ALIAS_FLAG);p.setColor(Color.WHITE);p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(1.8f);p.setStrokeCap(Paint.Cap.ROUND);p.setStrokeJoin(Paint.Join.ROUND);
        switch(id){
            case "driver":
                c.drawRoundRect(6,6,18,18,2,2,p);c.drawRect(9,9,15,15,p);
                for(int i=8;i<=16;i+=4){c.drawLine(i,3,i,6,p);c.drawLine(i,18,i,21,p);c.drawLine(3,i,6,i,p);c.drawLine(18,i,21,i,p);}break;
            case "settings":
                c.drawCircle(12,12,4,p);c.drawCircle(12,12,8,p);
                for(int i=0;i<8;i++){c.save();c.rotate(i*45,12,12);c.drawLine(12,2,12,4,p);c.restore();}break;
            case "graphics":
                c.drawRoundRect(3,4,21,17,2,2,p);c.drawLine(12,17,12,21,p);c.drawLine(8,21,16,21,p);line(c,p,6,13,10,9,13,12,18,7);break;
            case "touch":
                c.drawRoundRect(3,7,21,18,5,5,p);c.drawLine(6,12,12,12,p);c.drawLine(9,9,9,15,p);c.drawCircle(16,11,0.8f,p);c.drawCircle(18,14,0.8f,p);break;
            case "language": case "globe":
                c.drawCircle(12,12,9,p);c.drawOval(8,3,16,21,p);c.drawLine(3,12,21,12,p);c.drawLine(5,7,19,7,p);c.drawLine(5,17,19,17,p);break;
            case "multiplayer":
                c.drawCircle(9,7,3,p);c.drawArc(2,11,16,24,180,180,false,p);c.drawArc(13,4,20,11,-90,180,false,p);c.drawArc(13,11,23,23,270,90,false,p);break;
            case "server":
                c.drawRoundRect(3,4,21,11,2,2,p);c.drawRoundRect(3,13,21,20,2,2,p);c.drawLine(6,7.5f,7,7.5f,p);c.drawLine(6,16.5f,7,16.5f,p);c.drawLine(15,7.5f,18,7.5f,p);c.drawLine(15,16.5f,18,16.5f,p);break;
            case "wifi":
                c.drawArc(1,5,23,23,225,90,false,p);c.drawArc(5,9,19,23,225,90,false,p);c.drawArc(9,13,15,19,225,90,false,p);c.drawCircle(12,18,0.9f,p);break;
            case "chat":
                line(c,p,4,4,20,4,20,16,11,16,6,20,6,16,4,16,4,4);c.drawLine(8,8,16,8,p);c.drawLine(8,12,14,12,p);break;
            case "mic":
                c.drawRoundRect(9,2,15,14,3,3,p);c.drawArc(5,7,19,18,0,180,false,p);c.drawLine(12,18,12,22,p);c.drawLine(8,22,16,22,p);break;
            case "refresh":
                c.drawArc(4,4,20,20,-45,290,false,p);line(c,p,20,3,20,9,14,9);break;
            case "plus":
                c.drawLine(12,5,12,19,p);c.drawLine(5,12,19,12,p);break;
            case "close":
                c.drawLine(6,6,18,18,p);c.drawLine(18,6,6,18,p);break;
            case "exit":
                line(c,p,12,4,4,4,4,20,12,20);c.drawLine(9,12,21,12,p);line(c,p,16,7,21,12,16,17);break;
            case "join":
                line(c,p,12,4,20,4,20,20,12,20);c.drawLine(3,12,16,12,p);line(c,p,11,7,16,12,11,17);break;
            case "check":
                line(c,p,4,12,10,18,20,6);break;
            case "lock":
                c.drawRoundRect(5,10,19,21,2,2,p);c.drawArc(8,2,16,12,180,180,false,p);c.drawLine(12,14,12,17,p);break;
            case "folder":
                line(c,p,3,7,3,4,9,4,12,7,21,7,21,19,3,19,3,7);break;
            case "download":
                c.drawLine(12,3,12,15,p);line(c,p,7,10,12,15,17,10);line(c,p,4,16,4,21,20,21,20,16);break;
            case "edit":
                line(c,p,4,20,8,19,20,7,16,3,4,15,4,20);c.drawLine(13,6,17,10,p);break;
            case "send":
                line(c,p,3,3,21,12,3,21,7,12,3,3);c.drawLine(7,12,21,12,p);break;
            case "shield":
                line(c,p,12,3,20,6,19,15,12,21,5,15,4,6,12,3);c.drawLine(12,7,12,16,p);break;
            case "pulse":
                line(c,p,2,12,7,12,10,5,14,19,17,12,22,12);break;
            default: c.drawCircle(12,12,7,p);break;
        }
        CACHE.put(key,b);return b;
    }
    private static void line(Canvas c,Paint p,float... xy){
        Path path=new Path();path.moveTo(xy[0],xy[1]);
        for(int i=2;i<xy.length;i+=2)path.lineTo(xy[i],xy[i+1]);
        c.drawPath(path,p);
    }
}
