package com.dsrnative.app;

import android.graphics.*;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.*;
import android.widget.FrameLayout;
import java.util.ArrayList;
import java.util.Locale;

/** Non-interactive pickup feed. Only confirmed local native pickups enter this queue. */
final class PickupNotices {
    private static final long IN=120, HOLD=2600, OUT=180, MOVE=160;
    private static final int MAX=4, PENDING=64;
    private final GameActivity activity;
    private final Handler ui=new Handler(Looper.getMainLooper());
    private Feed feed;
    private FrameLayout panel;
    private boolean active;
    PickupNotices(GameActivity activity){this.activity=activity;}
    private final Runnable poll=new Runnable(){
        @Override public void run(){
            if(!active)return;
            try{
                int[] data=SettingsMenu.nativePickupNotices();
                if(data!=null&&data.length%2==0&&activity.hasWindowFocus()){
                    for(int i=0;i<data.length;i+=2){
                        if(data[i+1]>0&&attach())feed.add(data[i],data[i+1]);
                    }
                }
            }catch(UnsatisfiedLinkError ignored){}
            if(active)ui.postDelayed(this,150);
        }
    };
    void start(){
        if(active)return;active=true;
        try{SettingsMenu.nativePickupNotices();}catch(UnsatisfiedLinkError ignored){}
        ui.post(poll);
    }
    void stop(){
        active=false;ui.removeCallbacks(poll);detach();
        try{SettingsMenu.nativePickupNotices();}catch(UnsatisfiedLinkError ignored){}
    }
    private int dp(float n){return Math.round(n*activity.getResources().getDisplayMetrics().density);}
    private boolean attach(){
        if(panel!=null)return true;
        View decor=activity.getWindow().getDecorView();
        if(decor.getWindowToken()==null||decor.getWidth()<=0)return false;
        int right=0,top=0,left=0;
        WindowInsets in=decor.getRootWindowInsets();
        if(android.os.Build.VERSION.SDK_INT>=28&&in!=null&&in.getDisplayCutout()!=null){
            right=in.getDisplayCutout().getSafeInsetRight();top=in.getDisplayCutout().getSafeInsetTop();
            left=in.getDisplayCutout().getSafeInsetLeft();
        }
        int width=Math.max(1,Math.min(dp(270),(decor.getWidth()-left-right)*36/100));
        WindowManager.LayoutParams lp=new WindowManager.LayoutParams(width,dp(29*MAX+4),
            WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
            WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE|WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE,
            PixelFormat.TRANSLUCENT);
        lp.token=decor.getWindowToken();lp.gravity=Gravity.TOP|Gravity.RIGHT;lp.x=right+dp(10);lp.y=top+dp(8);
        FrameLayout root=new FrameLayout(activity);
        root.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS);
        Feed f=new Feed();root.addView(f,new FrameLayout.LayoutParams(-1,-1));
        try{activity.getWindowManager().addView(root,lp);panel=root;feed=f;return true;}
        catch(RuntimeException e){return false;}
    }
    private void detach(){
        FrameLayout old=panel;panel=null;feed=null;
        if(old!=null)try{activity.getWindowManager().removeViewImmediate(old);}catch(RuntimeException ignored){}
    }
    private static final class Entry{
        final int id;long qty,created,expires,moved;
        float from,to;
        Entry(int id,int qty){this.id=id;this.qty=qty;}
        float y(long now){float t=ease((now-moved)/(float)MOVE);return from+(to-from)*t;}
    }
    private static float ease(float t){t=Math.max(0,Math.min(1,t));return t*t*(3-2*t);}
    private final class Feed extends View{
        final ArrayList<Entry> rows=new ArrayList<>(),pending=new ArrayList<>();
        final Paint p=new Paint(Paint.ANTI_ALIAS_FLAG);
        final Path path=new Path();
        Shader shade;
        Feed(){super(activity);setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);}
        @Override protected void onSizeChanged(int w,int h,int ow,int oh){
            if(w>0)shade=new LinearGradient(0,0,w,0,new int[]{0x00110E0A,0xDD110E0A,0xC00B0906},new float[]{0,.22f,1},Shader.TileMode.CLAMP);
        }
        void add(int id,int qty){
            long now=SystemClock.uptimeMillis();
            for(Entry e:rows)if(e.id==id&&now<e.expires+OUT){
                e.qty=Math.min(999999999L,e.qty+qty);e.expires=now+HOLD;invalidate();return;
            }
            for(Entry e:pending)if(e.id==id){e.qty=Math.min(999999999L,e.qty+qty);return;}
            if(pending.size()<PENDING)pending.add(new Entry(id,qty));
            advance(now);invalidate();
        }
        void advance(long now){
            boolean changed=false;
            for(int i=rows.size()-1;i>=0;i--)if(now>=rows.get(i).expires+OUT){rows.remove(i);changed=true;}
            while(rows.size()<MAX&&!pending.isEmpty()){
                Entry e=pending.remove(0);e.created=now;e.expires=now+IN+HOLD;e.from=-dp(12);e.to=0;e.moved=now;
                rows.add(0,e);changed=true;
            }
            if(changed)for(int i=0;i<rows.size();i++){
                Entry e=rows.get(i);e.from=e.y(now);e.to=dp(29*i);e.moved=now;
            }
        }
        @Override protected void onDraw(Canvas c){
            super.onDraw(c);long now=SystemClock.uptimeMillis();advance(now);
            if(rows.isEmpty()){if(feed==this)ui.post(()->{if(feed==this&&rows.isEmpty()&&pending.isEmpty())detach();});return;}
            for(int i=rows.size()-1;i>=0;i--){
                Entry e=rows.get(i);float a=ease((now-e.created)/(float)IN);
                if(now>=e.expires)a*=1-ease((now-e.expires)/(float)OUT);
                c.save();c.translate(0,e.y(now)+dp(2));
                int layer=c.saveLayerAlpha(0,0,getWidth(),dp(27),Math.round(a*255));
                p.setStyle(Paint.Style.FILL);p.setShader(shade);c.drawRect(0,0,getWidth(),dp(26),p);p.setShader(null);
                p.setColor(0x667C6C4C);p.setStrokeWidth(Math.max(1,dp(.5f)));c.drawLine(dp(8),dp(25),getWidth(),dp(25),p);
                c.save();c.translate(dp(12),dp(4));c.scale(dp(18)/24f,dp(18)/24f);glyph(c,e.id);c.restore();
                p.setStyle(Paint.Style.FILL);p.setTypeface(Typeface.create("serif",Typeface.NORMAL));p.setTextSize(dp(13));p.setColor(0xFFE6DDC8);
                p.setShadowLayer(dp(1),0,dp(1),Color.BLACK);
                String suffix=" (x"+e.qty+")";String name=name(e.id);
                float space=Math.max(0,getWidth()-dp(39)-p.measureText(suffix));
                String label=android.text.TextUtils.ellipsize(name,new android.text.TextPaint(p),space,android.text.TextUtils.TruncateAt.END).toString()+suffix;
                c.drawText(label,dp(35),dp(13)-(p.ascent()+p.descent())/2,p);p.clearShadowLayer();
                c.restoreToCount(layer);c.restore();
            }
            postInvalidateOnAnimation();
        }
        void poly(Canvas c,float... xy){
            path.reset();path.moveTo(xy[0],xy[1]);for(int i=2;i<xy.length;i+=2)path.lineTo(xy[i],xy[i+1]);path.close();c.drawPath(path,p);
        }
        void glyph(Canvas c,int code){
            int cat=code>>>28,id=code&0xfffffff;
            p.setStyle(Paint.Style.FILL);p.setColor(0xFFC6B48A);
            if(cat==4&&(id==500||id==501)){
                p.setColor(0xFFE1DBCE);path.reset();path.moveTo(12,1);path.cubicTo(23,9,21,18,12,23);path.cubicTo(2,18,1,9,12,1);path.close();c.drawPath(path,p);
                p.setColor(0xFF171615);c.drawOval(7,7,17,19,p);if(id==501){p.setColor(0xFFB9B4A8);c.drawCircle(18,6,3,p);}
            }else if(cat==4&&id==1000){
                p.setColor(0xFFABA59A);poly(c,3,17,6,6,15,2,22,11,16,22,8,21);p.setColor(0xFF615D55);poly(c,6,6,15,2,12,14,3,17);
            }else if(cat==0){
                poly(c,17,1,22,2,21,7,9,19,6,16);c.drawRect(4,15,12,18,p);c.drawRect(3,18,6,23,p);
            }else if(cat==1){
                poly(c,8,2,16,2,22,7,19,13,17,11,18,22,6,22,7,11,5,13,2,7);p.setColor(0xFF615744);c.drawRect(11,4,13,20,p);
            }else if(cat==2){
                p.setStyle(Paint.Style.STROKE);p.setStrokeWidth(4);c.drawCircle(12,13,7,p);p.setStyle(Paint.Style.FILL);poly(c,7,5,12,1,17,5,12,9);
            }else{
                c.drawRoundRect(5,7,19,22,5,5,p);c.drawRect(9,2,15,8,p);p.setColor(0xFF71614B);c.drawRect(7,12,17,17,p);
            }
        }
    }
    private static String name(int code){
        boolean pt="pt".equals(Locale.getDefault().getLanguage());
        int cat=code>>>28,id=code&0xfffffff;
        if(cat==4){
            switch(id){
                case 500:return pt?"Humanidade":"Humanity";
                case 501:return pt?"Humanidades Gêmeas":"Twin Humanities";
                case 1000:return pt?"Fragmento de Titanita":"Titanite Shard";
                default:break;
            }
        }
        String category=cat==0?(pt?"Arma":"Weapon"):cat==1?(pt?"Armadura":"Armor"):cat==2?(pt?"Anel":"Ring"):(pt?"Item":"Item");
        return category+" #"+id;
    }
}
