package com.dsrnative.app;

import android.app.Dialog;
import android.content.Context;
import android.content.DialogInterface;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.LinkedHashMap;
import java.util.Map;

/** Lightweight themed dialogs shared by the launcher, settings and multiplayer. */
final class EnhancedDialog extends Dialog {
    static final int BUTTON_POSITIVE = DialogInterface.BUTTON_POSITIVE;
    static final int BUTTON_NEGATIVE = DialogInterface.BUTTON_NEGATIVE;
    static final int BUTTON_NEUTRAL = DialogInterface.BUTTON_NEUTRAL;
    private static final int GOLD = SettingsMenu.GOLD, TEXT = SettingsMenu.TEXT, DIM = SettingsMenu.DIM;
    private final Map<Integer, TextView> buttons = new LinkedHashMap<>();
    private final boolean cancelable;
    private final LinearLayout root;
    private EnhancedDialog(Builder b) {
        super(b.context);
        cancelable = b.cancelable;
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        setCancelable(cancelable);
        setCanceledOnTouchOutside(false);
        Context c = b.context;
        root = new LinearLayout(c);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(c,16), dp(c,12), dp(c,16), dp(c,12));
        root.setBackground(shape(c,0xFF151413,14,0xFF75603B));
        root.setFocusableInTouchMode(true);
        if (b.title != null) {
            TextView title = text(c,b.title,20,GOLD);
            root.addView(title);
            View line = new View(c);
            line.setBackgroundColor(0xFF55452C);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1,dp(c,1));
            lp.setMargins(0,dp(c,8),0,dp(c,8));
            root.addView(line,lp);
        }
        LinearLayout content = new LinearLayout(c);
        content.setOrientation(LinearLayout.VERTICAL);
        if (b.message != null) {
            TextView message = text(c,b.message,15,TEXT);
            message.setPadding(0,dp(c,4),0,dp(c,8));
            content.addView(message);
        }
        if (b.items != null) for (int i=0;i<b.items.length;i++) {
            final int index=i;
            TextView item = action(c,b.items[i],false);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1,-2);
            lp.bottomMargin=dp(c,5);
            content.addView(item,lp);
            item.setOnClickListener(v -> { dismiss(); b.itemListener.onClick(this,index); });
        }
        if (b.view != null) {
            styleFields(b.view);
            content.addView(b.view,new LinearLayout.LayoutParams(-1,-2));
        }
        // Existing content may already scroll; avoid nesting its ScrollView.
        if (b.view instanceof ScrollView) {
            ViewGroup parent=(ViewGroup)b.view.getParent();
            parent.removeView(b.view);
            if (content.getChildCount()>0) root.addView(content);
            root.addView(b.view,new LinearLayout.LayoutParams(-1,-2,1));
        } else {
            ScrollView scroll=new ScrollView(c);
            scroll.setFillViewport(false);
            scroll.addView(content,new ScrollView.LayoutParams(-1,-2));
            root.addView(scroll,new LinearLayout.LayoutParams(-1,-2,1));
        }
        if (!b.actions.isEmpty()) {
            LinearLayout bar=new LinearLayout(c);
            bar.setGravity(Gravity.END|Gravity.CENTER_VERTICAL);
            for (int id : new int[]{BUTTON_NEUTRAL,BUTTON_NEGATIVE,BUTTON_POSITIVE}) {
                ButtonSpec spec=b.actions.get(id);
                if (spec==null) continue;
                TextView button=action(c,spec.label,id==BUTTON_POSITIVE);
                MenuIcons.apply(button,id==BUTTON_POSITIVE?"check":id==BUTTON_NEGATIVE?"close":"settings");
                LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(0,-2,1);
                lp.leftMargin=dp(c,5);
                bar.addView(button,lp);
                buttons.put(id,button);
                button.setOnClickListener(v -> {
                    dismiss();
                    if(spec.listener!=null)spec.listener.onClick(this,id);
                });
            }
            root.addView(bar,new LinearLayout.LayoutParams(-1,-2));
        }
        setContentView(root);
        Window w=getWindow();
        if(w!=null){
            w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            w.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            w.setDimAmount(.55f);
            w.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE
                    |WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN);
        }
        root.requestFocus();
        setOnKeyListener((d,key,e)->{
            if(key==KeyEvent.KEYCODE_BUTTON_B) {
                if(e.getAction()==KeyEvent.ACTION_DOWN && e.getRepeatCount()==0 && cancelable) cancel();
                return true;
            }
            if(key==KeyEvent.KEYCODE_BUTTON_A) {
                if(e.getAction()==KeyEvent.ACTION_DOWN && e.getRepeatCount()==0) {
                    View focused=getCurrentFocus();
                    if(focused instanceof EditText) {
                        InputMethodManager imm=(InputMethodManager)c.getSystemService(Context.INPUT_METHOD_SERVICE);
                        if(imm!=null) imm.showSoftInput(focused,InputMethodManager.SHOW_IMPLICIT);
                    } else if(focused!=null) focused.performClick();
                }
                return true;
            }
            return false;
        });
    }
    @Override protected void onStart() {
        super.onStart();
        Window w=getWindow();
        if(w!=null) {
            android.util.DisplayMetrics m=getContext().getResources().getDisplayMetrics();
            w.setLayout(Math.min((int)(m.widthPixels*.85f),dp(getContext(),640)), -2);
        }
    }
    TextView getButton(int id){return buttons.get(id);}
    static int dp(Context c,float n){return Math.round(n*c.getResources().getDisplayMetrics().density);}
    static GradientDrawable shape(Context c,int fill,float radius,int stroke){
        GradientDrawable d=new GradientDrawable();
        d.setColor(fill);d.setCornerRadius(dp(c,radius));
        if(stroke!=0)d.setStroke(Math.max(1,dp(c,1)),stroke);
        return d;
    }
    static TextView text(Context c,CharSequence value,float size,int color){
        TextView t=new TextView(c);t.setText(value);t.setTextSize(size);t.setTextColor(color);return t;
    }
    static TextView action(Context c,CharSequence value,boolean primary){
        TextView t=text(c,value,15,primary?0xFF19150E:TEXT);
        t.setGravity(Gravity.CENTER);t.setMinHeight(dp(c,44));
        t.setPadding(dp(c,10),dp(c,7),dp(c,10),dp(c,7));
        t.setFocusable(true);t.setClickable(true);
        StateListDrawable bg=new StateListDrawable();
        bg.addState(new int[]{android.R.attr.state_focused},shape(c,primary?0xFFE4C37D:0xFF39332A,8,0xFFF5D48E));
        bg.addState(new int[]{android.R.attr.state_pressed},shape(c,primary?0xFFE4C37D:0xFF39332A,8,GOLD));
        bg.addState(new int[]{},shape(c,primary?GOLD:0xFF242321,8,0xFF59492D));
        t.setBackground(bg);return t;
    }
    static void styleField(EditText e){
        Context c=e.getContext();
        e.setTextColor(TEXT);e.setHintTextColor(DIM);
        e.setTextSize(15);e.setMinHeight(dp(c,44));
        e.setPadding(dp(c,12),dp(c,8),dp(c,12),dp(c,8));
        StateListDrawable bg=new StateListDrawable();
        bg.addState(new int[]{android.R.attr.state_focused},shape(c,0xFF29251E,7,GOLD));
        bg.addState(new int[]{},shape(c,0xFF211F1C,7,0xFF56472F));
        e.setBackgroundTintList(null);
        e.setBackground(bg);
    }
    private static void styleFields(View v){
        if(v instanceof EditText)styleField((EditText)v);
        else if(v instanceof ViewGroup){
            ViewGroup group=(ViewGroup)v;
            for(int i=0;i<group.getChildCount();i++)styleFields(group.getChildAt(i));
        }
    }
    private static final class ButtonSpec {
        final CharSequence label;final DialogInterface.OnClickListener listener;
        ButtonSpec(CharSequence label,DialogInterface.OnClickListener listener){this.label=label;this.listener=listener;}
    }
    static final class Builder {
        final Context context;
        CharSequence title,message;View view;CharSequence[] items;
        DialogInterface.OnClickListener itemListener;
        boolean cancelable=true;
        final Map<Integer,ButtonSpec> actions=new LinkedHashMap<>();
        Builder(Context c){context=c;}
        Builder setTitle(CharSequence v){title=v;return this;}
        Builder setMessage(CharSequence v){message=v;return this;}
        Builder setView(View v){view=v;return this;}
        Builder setItems(CharSequence[] v,DialogInterface.OnClickListener l){items=v;itemListener=l;return this;}
        Builder setCancelable(boolean v){cancelable=v;return this;}
        Builder setPositiveButton(CharSequence v,DialogInterface.OnClickListener l){actions.put(BUTTON_POSITIVE,new ButtonSpec(v,l));return this;}
        Builder setNegativeButton(CharSequence v,DialogInterface.OnClickListener l){actions.put(BUTTON_NEGATIVE,new ButtonSpec(v,l));return this;}
        Builder setNeutralButton(CharSequence v,DialogInterface.OnClickListener l){actions.put(BUTTON_NEUTRAL,new ButtonSpec(v,l));return this;}
        Builder setPositiveButton(int v,DialogInterface.OnClickListener l){return setPositiveButton(context.getText(v),l);}
        Builder setNegativeButton(int v,DialogInterface.OnClickListener l){return setNegativeButton(context.getText(v),l);}
        EnhancedDialog create(){return new EnhancedDialog(this);}
    }
}
