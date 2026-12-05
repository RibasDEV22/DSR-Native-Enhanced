package com.dsrnative.app;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Intent;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.view.Gravity;
import android.widget.TextView;

/**
 * Foreground helper in a separate process: the old game must be gone before
 * the personal save can be mounted. No native game library is loaded here.
 */
public final class SaveReloadActivity extends Activity {
    static final String OLD_PID="dsrm.old_game_pid";
    private final Handler main=new Handler(Looper.getMainLooper());
    private int oldPid;
    private long deadline;
    private TextView message;
    private boolean launched;
    @Override protected void onCreate(Bundle state){
        super.onCreate(state);
        message=new TextView(this);
        message.setGravity(Gravity.CENTER);
        message.setTextColor(0xffffffff);
        message.setTextSize(18);
        message.setText("Reforged — loading personal save…");
        setContentView(message);
        oldPid=getIntent().getIntExtra(OLD_PID,-1);
        if(oldPid<=0||oldPid==android.os.Process.myPid()){fail();return;}
        deadline=SystemClock.elapsedRealtime()+10000;
        // This activity is internal-only and receives the PID from GameActivity.
        // Killing the old process keeps all of its outstanding writes on the
        // temporary root; never change that root to the personal one in place.
        ActivityManager manager=(ActivityManager)getSystemService(ACTIVITY_SERVICE);
        boolean verified=false;
        if(manager!=null){
            java.util.List<ActivityManager.RunningAppProcessInfo> running=manager.getRunningAppProcesses();
            if(running!=null)for(ActivityManager.RunningAppProcessInfo process:running){
                if(process.pid==oldPid&&process.uid==android.os.Process.myUid()&&getPackageName().equals(process.processName)){
                    verified=true;break;
                }
            }
        }
        if(verified)android.os.Process.killProcess(oldPid);
        // If the old process is already gone, polling confirms it. If its
        // identity cannot be proven, fail closed instead of killing a reused PID.
        main.post(this::awaitExit);
    }
    private void awaitExit(){
        if(isFinishing()||isDestroyed()||launched)return;
        try{Os.kill(oldPid,0);}
        catch(ErrnoException e){
            if(e.errno==OsConstants.ESRCH){launchPersonal();return;}
            fail();return;
        }
        if(SystemClock.elapsedRealtime()>=deadline){fail();return;}
        main.postDelayed(this::awaitExit,80);
    }
    private void launchPersonal(){
        try{
            Intent game=new Intent(this,GameActivity.class);
            game.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK|Intent.FLAG_ACTIVITY_CLEAR_TASK);
            startActivity(game);
            launched=true;
            finishAndRemoveTask();
        }catch(RuntimeException e){fail();}
    }
    private void fail(){
        message.setText("Personal save protected. Tap to close, then reopen Reforged.");
        message.setOnClickListener(v->finishAndRemoveTask());
    }
    @Override protected void onDestroy(){main.removeCallbacksAndMessages(null);super.onDestroy();}
}
