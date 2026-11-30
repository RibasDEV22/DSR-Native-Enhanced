package com.dsrnative.app;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.os.Handler;
import android.os.Looper;
import android.text.TextPaint;
import android.text.TextUtils;
import android.view.DisplayCutout;
import android.view.Gravity;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;
import java.util.ArrayList;
import java.util.List;
import java.util.function.Supplier;

/** Read-only HUD. Values are observations, never gameplay authority. */
final class PlayerHealthOverlay {
    private final GameActivity activity;
    private final Supplier<MultiplayerClient> client;
    private final Handler ui=new Handler(Looper.getMainLooper());
    private final Runnable poll=this::sample;
    private Hud hud;
    private boolean resumed;
    private static final class Row {
        final String name;final MultiplayerClient.Health hp;final boolean mimic;
        Row(String n,MultiplayerClient.Health h,boolean m){name=n;hp=h;mimic=m;}
    }
    PlayerHealthOverlay(GameActivity a,Supplier<MultiplayerClient> c){activity=a;client=c;}
    void foreground(boolean active){resumed=active;ui.removeCallbacks(poll);if(active)ui.post(poll);else hide();}
    void close(){foreground(false);}
    void reposition(){hide();}
    private int dp(float n){return Math.round(n*activity.getResources().getDisplayMetrics().density);}
    private void sample(){
        if(!resumed)return;
        try{
            MultiplayerClient mp=client.get();
            long[] hp=SettingsMenu.nativePlayerHealth();
            long local=hp!=null && hp.length==3?hp[0]:0;
            long mimic=hp!=null && hp.length==3?hp[1]:0;
            boolean present=hp!=null && hp.length==3 && hp[2]!=0;
            List<Row> rows=new ArrayList<>();
            if(mp!=null){
                mp.publishHealth(local);
                if(mp.room!=null)for(MultiplayerClient.Member m:mp.members){
                    if(!m.online)continue;
                    MultiplayerClient.Health value=m.id.equals(mp.self)?MultiplayerClient.Health.from(local):mp.healthFor(m.id);
                    rows.add(new Row(m.name,value,false));
                }
            }
            if(present)rows.add(new Row("PlayerMimic · offline",MultiplayerClient.Health.from(mimic),true));
            if(rows.isEmpty()||!activity.hasWindowFocus()||TouchControls.sEditing)hide();
            else show(rows);
        }catch(RuntimeException|UnsatisfiedLinkError failure){hide();}
        finally{if(resumed)ui.postDelayed(poll,200);}
    }
    private void hide(){if(hud==null)return;try{activity.getWindowManager().removeViewImmediate(hud);}catch(IllegalArgumentException ignored){}hud=null;}
    private void show(List<Row> rows){
        View decor=activity.getWindow().getDecorView();
        if(decor.getWindowToken()==null||decor.getWidth()<=0||decor.getHeight()<=0)return;
        int width=Math.min(dp(164),decor.getWidth()/5);
        int step=Math.min(dp(30),Math.max(dp(16),(decor.getHeight()*2/5-dp(6))/rows.size()));
        int height=step*rows.size()+dp(6);
        WindowInsets in=decor.getRootWindowInsets();DisplayCutout cut=in==null?null:in.getDisplayCutout();
        int x=dp(12)+(cut==null?0:cut.getSafeInsetLeft());
        int y=TouchControls.chatDockY(x,decor.getHeight()/3,width,height,dp(4));
        if(y<0||y+height>decor.getHeight()*3/4){
            y=TouchControls.chatDockY(x,decor.getHeight()/5,width,height,dp(3));
        }
        if(y<0||y+height>decor.getHeight()*4/5){hide();return;}
        if(hud==null){
            hud=new Hud();
            WindowManager.LayoutParams lp=new WindowManager.LayoutParams(width,height,WindowManager.LayoutParams.TYPE_APPLICATION_SUB_PANEL,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE|WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE|WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,PixelFormat.TRANSLUCENT);
            lp.token=decor.getWindowToken();lp.gravity=Gravity.TOP|Gravity.LEFT;lp.x=x;lp.y=y;
            try{activity.getWindowManager().addView(hud,lp);}catch(WindowManager.BadTokenException failure){hud=null;return;}
        }else{
            WindowManager.LayoutParams lp=(WindowManager.LayoutParams)hud.getLayoutParams();
            if(lp.height!=height||lp.width!=width||lp.x!=x||lp.y!=y){lp.height=height;lp.width=width;lp.x=x;lp.y=y;activity.getWindowManager().updateViewLayout(hud,lp);}
        }
        hud.rows=rows;hud.invalidate();
    }
    private final class Hud extends View {
        final TextPaint text=new TextPaint(Paint.ANTI_ALIAS_FLAG);
        final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG);
        List<Row> rows=new ArrayList<>();
        Hud(){super(activity);setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);}
        @Override protected void onDraw(Canvas canvas){
            super.onDraw(canvas);
            float w=getWidth(),pad=dp(3),step=(getHeight()-2*pad)/Math.max(1,rows.size());
            float font=Math.min(dp(10),step*.43f);
            for(int i=0;i<rows.size();i++){
                float y=pad+i*step;if(y+step>getHeight()+pad)break;
                Row row=rows.get(i);String number=row.hp==null?"—":row.hp.current+"/"+row.hp.maximum;
                text.setTextSize(font);text.setColor(0xffe8dfc9);text.setShadowLayer(dp(1),0,dp(1),0xff000000);
                float nw=text.measureText(number);
                canvas.drawText(number,w-pad-nw,y+font,text);
                CharSequence name=TextUtils.ellipsize(row.name,text,Math.max(0,w-3*pad-nw),TextUtils.TruncateAt.END);
                canvas.drawText(name.toString(),pad,y+font,text);
                float top=y+step*.57f,bottom=top+Math.max(dp(2),step*.22f),right=w-pad;
                paint.setColor(0xdd141411);canvas.drawRect(pad,top,right,bottom,paint);
                paint.setColor(0xff746449);paint.setStyle(Paint.Style.STROKE);paint.setStrokeWidth(dp(1));canvas.drawRect(pad,top,right,bottom,paint);paint.setStyle(Paint.Style.FILL);
                if(row.hp!=null){float ratio=(float)row.hp.current/row.hp.maximum;paint.setColor(row.mimic?0xffa65743:0xffa83232);canvas.drawRect(pad,top,pad+(right-pad)*ratio,bottom,paint);}
            }
        }
    }
}
