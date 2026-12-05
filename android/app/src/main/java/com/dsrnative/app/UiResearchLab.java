package com.dsrnative.app;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.view.animation.DecelerateInterpolator;
import android.view.animation.AccelerateInterpolator;
import android.view.animation.LinearInterpolator;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

/**
 * Reforged notification laboratory. Local Android application-panel renderer only:
 * no guest calls, network messages, save mutations, or game render hooks.
 */
final class UiResearchLab {
    private static final String[] TYPES = {"Aviso", "Banner", "Status", "Diálogo (visual)", "Briefing"};
    private static final String[] SUBTITLES = {"Alerta de invasão · faixa inferior", "Marco importante · centro da tela",
        "Estado da sessão · canto superior", "Mensagem emoldurada · centro", "Informação de missão · lateral"};
    private static final String[] HEADERS = {"ALERTA DO MUNDO", "REFORGED", "ESTADO DA SESSÃO", "MENSAGEM", "INFORMAÇÃO"};
    private static final String[] EXAMPLES = {"Artorias invadiu seu mundo!", "VITÓRIA", "Conexão estabelecida",
        "O espírito aliado retornou ao seu mundo.", "Um aliado entrou na sessão."};
    private static final int[] DEFAULT_COLORS = {0xFFE17B70, 0xFFE7C078, 0xFF8CD3AA, 0xFFC9BDA5, 0xFF8CBDE1};
    private static final String[] PALETTES = {"Automática", "Carmesim", "Ouro", "Esmeralda", "Azul glacial", "Violeta", "Prata"};
    private static final int[] COLORS = {0, 0xFFE17B70, 0xFFE7C078, 0xFF8CD3AA, 0xFF8CBDE1, 0xFFC2A4E7, 0xFFD5DBE3};
    private static final String[] ICONS = {"Automático", "Alerta", "Emblema", "Escudo", "Pergaminho", "Bússola", "Sem ícone"};
    private static final int[] DURATIONS = {2, 4, 6, 10};
    private static final String[] MOTIONS = {"Cinemática", "Suave", "Sem animação"};
    private static final Typeface SERIF = Typeface.create("serif", Typeface.NORMAL);
    private static final Typeface SERIF_BOLD = Typeface.create("serif", Typeface.BOLD);
    private static final Typeface SANS = Typeface.create("sans-serif-medium", Typeface.NORMAL);

    private final GameActivity activity;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private EnhancedDialog dialog;
    private View overlay;
    private ValueAnimator lifetime;
    private int type, duration = 1, palette, icon, motion, generation;
    private String draft = EXAMPLES[0];

    UiResearchLab(GameActivity activity) { this.activity = activity; }

    void open() {
        if (!allowed() || dialog != null) return;
        clearOverlay();
        LinearLayout body = column();
        body.addView(EnhancedDialog.text(activity,
            "REFORGED UI / LAB 02 · visual local, sem chamadas nativas do jogo.", 12, 0xFFB7AA92));
        section(body, "TIPO DE NOTIFICAÇÃO");
        FrameLayout[] cards = new FrameLayout[TYPES.length];
        TextView[] titles = new TextView[TYPES.length];
        for (int i = 0; i < TYPES.length; i++) {
            final int index = i;
            FrameLayout card = new FrameLayout(activity);
            cards[i] = card;
            LinearLayout row = new LinearLayout(activity);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(12),dp(9),dp(12),dp(9));
            Glyph glyph = new Glyph(activity, i, DEFAULT_COLORS[i]);
            row.addView(glyph, new LinearLayout.LayoutParams(dp(32),dp(32)));
            LinearLayout words = column();
            LinearLayout.LayoutParams wp = new LinearLayout.LayoutParams(0,-2,1);
            wp.leftMargin = dp(12);
            row.addView(words,wp);
            titles[i] = label(TYPES[i],15,DEFAULT_COLORS[i],SANS,Gravity.START);
            words.addView(titles[i]);
            words.addView(label(SUBTITLES[i],11,0xFFC1B6A4,SERIF,Gravity.START));
            card.addView(row,new FrameLayout.LayoutParams(-1,-2));
            card.setFocusable(true);
            card.setClickable(true);
            card.setContentDescription(TYPES[i] + ". " + SUBTITLES[i]);
            LinearLayout.LayoutParams cp = new LinearLayout.LayoutParams(-1,-2);
            cp.bottomMargin=dp(5);
            body.addView(card,cp);
            card.setOnClickListener(v -> { type=index; updateChoices(cards,titles); });
        }
        updateChoices(cards,titles);
        section(body,"CONTEÚDO");
        EditText input = new EditText(activity);
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
        input.setSingleLine(false);
        input.setMinLines(2);
        input.setMaxLines(4);
        input.setFilters(new InputFilter[]{new InputFilter.LengthFilter(240)});
        input.setHint("Digite sua mensagem");
        input.setText(draft);
        EnhancedDialog.styleField(input);
        body.addView(input);
        TextView example = EnhancedDialog.action(activity, "Carregar exemplo do tipo", false);
        example.setOnClickListener(v -> input.setText(EXAMPLES[type]));
        body.addView(example);

        section(body,"ESTILO E COMPORTAMENTO");
        TextView paletteButton = EnhancedDialog.action(activity,"Cor · "+PALETTES[palette],false);
        paletteButton.setOnClickListener(v -> {
            palette=(palette+1)%PALETTES.length;
            paletteButton.setText("Cor · "+PALETTES[palette]);
            paletteButton.setTextColor(accent(type,palette));
        });
        paletteButton.setTextColor(accent(type,palette));
        body.addView(paletteButton);
        TextView iconButton=EnhancedDialog.action(activity,"Ícone · "+ICONS[icon],false);
        iconButton.setOnClickListener(v -> {
            icon=(icon+1)%ICONS.length;
            iconButton.setText("Ícone · "+ICONS[icon]);
        });
        body.addView(iconButton);
        TextView motionButton=EnhancedDialog.action(activity,"Animação · "+MOTIONS[motion],false);
        motionButton.setOnClickListener(v -> {
            motion=(motion+1)%MOTIONS.length;
            motionButton.setText("Animação · "+MOTIONS[motion]);
        });
        body.addView(motionButton);
        TextView durationButton=EnhancedDialog.action(activity,"Duração · "+DURATIONS[duration]+" s",false);
        durationButton.setOnClickListener(v -> {
            duration=(duration+1)%DURATIONS.length;
            durationButton.setText("Duração · "+DURATIONS[duration]+" s");
        });
        body.addView(durationButton);
        dialog = new EnhancedDialog.Builder(activity).setTitle("UI Research · Reforged")
            .setView(body)
            .setNegativeButton("Cancelar", null)
            .setNeutralButton("Limpar", (d,w) -> clearOverlay())
            .setPositiveButton("Exibir no jogo", (d,w) -> {
                if (!allowed()) return;
                String message=input.getText().toString().trim();
                if (message.isEmpty()) {
                    Toast.makeText(activity,"Digite uma mensagem.",Toast.LENGTH_SHORT).show();
                    return;
                }
                show(type,message,DURATIONS[duration],palette,icon,motion);
            }).create();
        dialog.setOnDismissListener(d -> {draft=input.getText().toString(); dialog=null;});
        GameActivity.showImmersive(dialog);
    }

    private void section(LinearLayout parent,String text) {
        TextView heading=label(text,11,0xFFCDBB98,SANS,Gravity.START);
        heading.setLetterSpacing(.13f);
        heading.setPadding(0,dp(14),0,dp(6));
        parent.addView(heading);
    }

    private void updateChoices(FrameLayout[] cards,TextView[] titles) {
        for(int i=0;i<cards.length;i++) {
            boolean selected=i==type;
            cards[i].setBackground(EnhancedDialog.shape(activity,selected?0xFF302820:0xFF1B1A18,7,
                selected?DEFAULT_COLORS[i]:0xFF463D31));
            cards[i].setSelected(selected);
            titles[i].setText(TYPES[i]+(selected?"   · SELECIONADO":""));
        }
    }

    private boolean allowed() {
        return activity.developerActive() && !activity.isFinishing() && !activity.isDestroyed();
    }

    private void show(int kind,String message,int seconds,int selectedPalette,int selectedIcon,int selectedMotion) {
        clearOverlay();
        final int token=generation;
        ui.postDelayed(new Runnable() {
            int remaining=20;
            @Override public void run() {
                if(token!=generation||!allowed())return;
                View decor=activity.getWindow().getDecorView();
                if(!activity.hasWindowFocus()||decor.getWindowToken()==null||decor.getWidth()<=0||decor.getHeight()<=0) {
                    if(--remaining>0)ui.postDelayed(this,100);
                    return;
                }
                display(decor,kind,message,seconds,selectedPalette,selectedIcon,selectedMotion,token);
            }
        },250);
    }

    private void display(View decor,int kind,String message,int seconds,int selectedPalette,int selectedIcon,int selectedMotion,int token) {
        final int color=accent(kind,selectedPalette);
        final int glyph=selectedIcon==0?kind:selectedIcon==6?-1:selectedIcon-1;
        final boolean animate=selectedMotion!=2 && (Build.VERSION.SDK_INT<26||ValueAnimator.areAnimatorsEnabled());
        final boolean cinematic=animate && selectedMotion==0;
        LinearLayout content=column();
        FrameLayout frame=new FrameLayout(activity);
        frame.setClipChildren(false);
        frame.setClipToPadding(false);
        frame.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS);
        Ornament ornament=new Ornament(activity,kind,color);
        frame.addView(ornament,new FrameLayout.LayoutParams(-1,-1));
        frame.addView(content,new FrameLayout.LayoutParams(-1,-2));
        final int percent=kind==1?92:kind==2?35:kind==3?57:kind==4?40:71;
        final int max=kind==1?850:kind==2?350:kind==3?560:kind==4?420:730;
        int available=decor.getWidth();
        android.view.WindowInsets in=decor.getRootWindowInsets();
        int left=0,right=0,top=0,bottom=0;
        if(Build.VERSION.SDK_INT>=28 && in!=null && in.getDisplayCutout()!=null) {
            left=in.getDisplayCutout().getSafeInsetLeft();right=in.getDisplayCutout().getSafeInsetRight();
            top=in.getDisplayCutout().getSafeInsetTop();bottom=in.getDisplayCutout().getSafeInsetBottom();
        }
        available=Math.max(1,available-left-right);
        int width=Math.min(Math.max(1,available-dp(24)),Math.min(available*percent/100,dp(max)));
        int bodySize=kind==1?30:kind==2?15:kind==3?19:kind==4?17:20;
        if(width<dp(240)) bodySize=Math.min(bodySize,15);
        TextView main=label(message,bodySize,kind==1?color:0xFFF3EBDB,
            kind==1?SERIF_BOLD:SERIF,kind==1||kind==3?Gravity.CENTER:Gravity.START);
        main.setMaxLines(kind==1?3:kind==2?3:kind==3?5:4);
        main.setEllipsize(TextUtils.TruncateAt.END);
        main.setBreakStrategy(android.text.Layout.BREAK_STRATEGY_SIMPLE);
        main.setShadowLayer(dp(2),0,dp(1),0xE9000000);
        TextView kicker=label(HEADERS[kind],10,color,SANS,Gravity.START);
        kicker.setLetterSpacing(.18f);
        kicker.setPadding(0,0,0,dp(4));

        if(kind==0) {
            // Wide crimson event strip, engraved emblem left and hierarchy right.
            content.setPadding(dp(27),dp(15),dp(27),dp(16));
            LinearLayout row=row();
            addGlyph(row,glyph,color,48);
            LinearLayout words=column();
            LinearLayout.LayoutParams w=new LinearLayout.LayoutParams(0,-2,1);
            if(glyph>=0)w.leftMargin=dp(14);
            row.addView(words,w);words.addView(kicker);words.addView(main);
            content.addView(row);
        } else if(kind==1) {
            // Ceremonial centered title with crest and symmetrical rules.
            content.setGravity(Gravity.CENTER_HORIZONTAL);
            content.setPadding(dp(32),dp(12),dp(32),dp(16));
            if(glyph>=0) {
                Glyph emblem=new Glyph(activity,glyph,color);
                content.addView(emblem,new LinearLayout.LayoutParams(dp(47),dp(47)));
            }
            kicker.setGravity(Gravity.CENTER);
            content.addView(kicker);
            main.setLetterSpacing(.055f);
            content.addView(main,new LinearLayout.LayoutParams(-1,-2));
        } else if(kind==2) {
            // Compact corner status with seal and short message.
            content.setPadding(dp(13),dp(10),dp(12),dp(11));
            LinearLayout row=row();
            addGlyph(row,glyph,color,30);
            LinearLayout words=column();
            LinearLayout.LayoutParams w=new LinearLayout.LayoutParams(0,-2,1);
            if(glyph>=0)w.leftMargin=dp(9);
            row.addView(words,w);words.addView(kicker);words.addView(main);content.addView(row);
        } else if(kind==3) {
            // Framed ceremonial parchment, centered crest and body, decorative footer.
            content.setGravity(Gravity.CENTER_HORIZONTAL);
            content.setPadding(dp(26),dp(17),dp(26),dp(17));
            if(glyph>=0)content.addView(new Glyph(activity,glyph,color),new LinearLayout.LayoutParams(dp(34),dp(34)));
            kicker.setGravity(Gravity.CENTER);
            content.addView(kicker);
            View rule=new View(activity);rule.setBackgroundColor(withAlpha(color,115));
            LinearLayout.LayoutParams rp=new LinearLayout.LayoutParams(dp(76),dp(1));
            rp.topMargin=dp(4);rp.bottomMargin=dp(9);content.addView(rule,rp);
            content.addView(main,new LinearLayout.LayoutParams(-1,-2));
        } else {
            // Asymmetric briefing card, left accent rail, heading and body.
            content.setPadding(dp(18),dp(13),dp(15),dp(14));
            LinearLayout header=row();addGlyph(header,glyph,color,25);
            if(glyph>=0)kicker.setPadding(dp(9),0,0,0);
            header.addView(kicker);content.addView(header);
            main.setPadding(0,dp(7),0,0);
            content.addView(main);
        }
        int maxHeight=Math.max(dp(65),decor.getHeight()-top-bottom-dp(28));
        content.measure(View.MeasureSpec.makeMeasureSpec(width,View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(maxHeight,View.MeasureSpec.AT_MOST));
        int height=Math.min(maxHeight,Math.max(dp(44),content.getMeasuredHeight()));
        WindowManager.LayoutParams lp=new WindowManager.LayoutParams(width,height,
            WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
            WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE|WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE,
            PixelFormat.TRANSLUCENT);
        lp.token=decor.getWindowToken();
        if(kind==0) {lp.gravity=Gravity.BOTTOM|Gravity.CENTER_HORIZONTAL;lp.y=bottom+Math.max(dp(24),decor.getHeight()/6);}
        else if(kind==2) {lp.gravity=Gravity.TOP|Gravity.RIGHT;lp.x=right+dp(12);lp.y=top+dp(18);}
        else if(kind==4) {lp.gravity=Gravity.CENTER_VERTICAL|Gravity.LEFT;lp.x=left+dp(14);}
        else {lp.gravity=Gravity.CENTER;}
        try {
            if(animate) {
                frame.setAlpha(0f);
                if(cinematic) {
                    if(kind==0) frame.setTranslationY(dp(25));
                    else if(kind==1) {frame.setScaleX(.88f);frame.setScaleY(.88f);}
                    else if(kind==2) frame.setTranslationX(dp(36));
                    else if(kind==3) {frame.setScaleX(.95f);frame.setScaleY(.95f);frame.setTranslationY(dp(8));}
                    else frame.setTranslationX(-dp(36));
                }
            }
            activity.getWindowManager().addView(frame,lp);
            overlay=frame;
            if(animate) {
                frame.animate().alpha(1f).translationX(0).translationY(0).scaleX(1f).scaleY(1f)
                    .setDuration(cinematic?(kind==1?540:kind==3?420:320):180)
                    .setInterpolator(new DecelerateInterpolator(1.7f)).start();
            }
            if(cinematic) {
                lifetime=ValueAnimator.ofFloat(0f,1f);
                lifetime.setDuration(seconds*1000L);
                lifetime.setInterpolator(new LinearInterpolator());
                lifetime.addUpdateListener(a -> {
                    if(token!=generation||overlay!=frame)return;
                    ornament.progress=(float)a.getAnimatedValue();
                    ornament.invalidate();
                });
                lifetime.start();
            } else ornament.progress=0f;
            ui.postDelayed(() -> {
                if(token!=generation||overlay!=frame)return;
                if(!animate){clearOverlay();return;}
                frame.animate().alpha(0f)
                    .translationX(cinematic?(kind==2?dp(22):kind==4?-dp(22):0):0)
                    .translationY(cinematic&&kind==0?dp(13):0)
                    .scaleX(cinematic&&kind==1?1.04f:1f).scaleY(cinematic&&kind==1?1.04f:1f)
                    .setDuration(cinematic?300:150).setInterpolator(new AccelerateInterpolator())
                    .withEndAction(() -> {if(token==generation&&overlay==frame)clearOverlay();}).start();
            },seconds*1000L);
        } catch(RuntimeException e) {
            android.util.Log.w("DSRNative","UI Research preview unavailable",e);
            clearOverlay();
        }
    }

    private LinearLayout column(){LinearLayout v=new LinearLayout(activity);v.setOrientation(LinearLayout.VERTICAL);return v;}
    private LinearLayout row(){LinearLayout v=new LinearLayout(activity);v.setGravity(Gravity.CENTER_VERTICAL);return v;}
    private TextView label(String text,float size,int color,Typeface face,int gravity){
        TextView t=new TextView(activity);t.setText(text);t.setTextSize(size);t.setTextColor(color);
        t.setTypeface(face);t.setGravity(gravity);t.setIncludeFontPadding(false);return t;
    }
    private void addGlyph(LinearLayout row,int glyph,int color,int size){
        if(glyph>=0)row.addView(new Glyph(activity,glyph,color),new LinearLayout.LayoutParams(dp(size),dp(size)));
    }
    private static int accent(int kind,int selectedPalette){return selectedPalette==0?DEFAULT_COLORS[kind]:COLORS[selectedPalette];}
    private static int withAlpha(int color,int alpha){return (color&0x00FFFFFF)|(alpha<<24);}
    private int dp(float n){return EnhancedDialog.dp(activity,n);}

    /** Reusable vector seals, drawn without external assets or fonts. */
    private static final class Glyph extends View {
        private final Paint p=new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path path=new Path();
        private final int kind,color;
        Glyph(Context c,int kind,int color){super(c);this.kind=kind;this.color=color;setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);}
        @Override protected void onDraw(Canvas c){
            super.onDraw(c);
            float scale=Math.min(getWidth(),getHeight())/48f;
            c.save();c.translate((getWidth()-48*scale)/2,(getHeight()-48*scale)/2);c.scale(scale,scale);
            p.setStyle(Paint.Style.FILL);p.setColor(withAlpha(color,20));c.drawCircle(24,24,20,p);
            p.setStyle(Paint.Style.STROKE);p.setStrokeCap(Paint.Cap.ROUND);p.setStrokeJoin(Paint.Join.ROUND);p.setStrokeWidth(1.2f);
            p.setColor(withAlpha(color,135));c.drawCircle(24,24,20,p);c.drawCircle(24,24,17,p);
            p.setColor(color);p.setStrokeWidth(2f);
            if(kind==0){
                line(c,24,10,36,33,12,33,24,10);c.drawLine(24,17,24,25,p);
                p.setStyle(Paint.Style.FILL);c.drawCircle(24,29,1.4f,p);
            } else if(kind==1){
                line(c,24,9,34,24,24,39,14,24,24,9);line(c,24,15,29,24,24,33,19,24,24,15);
                c.drawLine(7,24,12,24,p);c.drawLine(36,24,41,24,p);
            } else if(kind==2){
                line(c,24,11,35,15,33,29,24,37,15,29,13,15,24,11);
                line(c,18,24,22,28,30,20);
            } else if(kind==3){
                c.drawRoundRect(15,12,33,36,2,2,p);c.drawLine(19,19,29,19,p);
                c.drawLine(19,24,29,24,p);c.drawLine(19,29,26,29,p);
            } else {
                c.drawCircle(24,24,10,p);line(c,24,13,28,24,24,35,20,24,24,13);
                c.drawLine(10,24,14,24,p);c.drawLine(34,24,38,24,p);
            }
            c.restore();
        }
        private void line(Canvas c,float... xy){path.reset();path.moveTo(xy[0],xy[1]);for(int i=2;i<xy.length;i+=2)path.lineTo(xy[i],xy[i+1]);c.drawPath(path,p);}
    }

    /** Geometry, gradients and timer ornament are local to this small panel. */
    private static final class Ornament extends View {
        private final Paint p=new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path path=new Path();
        private final RectF bounds=new RectF();
        private final int kind,color;
        private android.graphics.Shader shade;
        float progress;
        Ornament(Context c,int kind,int color){super(c);this.kind=kind;this.color=color;}
        @Override protected void onSizeChanged(int w,int h,int oldw,int oldh) {
            super.onSizeChanged(w,h,oldw,oldh);
            int tint=withAlpha(color,kind==0?52:34);
            if(kind<=1) shade=new android.graphics.LinearGradient(0,0,Math.max(1,w),0,
                new int[]{Color.TRANSPARENT,0xEB15110F,tint,0xEB15110F,Color.TRANSPARENT},
                new float[]{0,.13f,.5f,.87f,1},android.graphics.Shader.TileMode.CLAMP);
            else shade=new android.graphics.LinearGradient(0,0,Math.max(1,w),Math.max(1,h),
                new int[]{0xF51B1917,0xE90D0F11},null,android.graphics.Shader.TileMode.CLAMP);
        }
        @Override protected void onDraw(Canvas c){
            super.onDraw(c);float w=getWidth(),h=getHeight(),d=getResources().getDisplayMetrics().density;
            if(w<=0||h<=0)return;
            p.setStyle(Paint.Style.FILL);p.setShader(shade);
            if(kind==0||kind==1){
                // A dark readable center beneath the colored wash.
                p.setShader(null);p.setColor(0xDB0C0A09);
                path.reset();path.moveTo(0,h/2);path.lineTo(w*.075f,0);path.lineTo(w*.925f,0);
                path.lineTo(w,h/2);path.lineTo(w*.925f,h);path.lineTo(w*.075f,h);path.close();
                c.drawPath(path,p);p.setShader(shade);c.drawPath(path,p);
                p.setShader(null);p.setColor(withAlpha(color,kind==1?170:135));p.setStrokeWidth(d);
                c.drawLine(w*.12f,d,w*.88f,d,p);c.drawLine(w*.12f,h-d,w*.88f,h-d,p);
                diamond(c,w*.1f,h*.5f,3*d);diamond(c,w*.9f,h*.5f,3*d);
                if(kind==1){c.drawLine(w*.19f,5*d,w*.81f,5*d,p);c.drawLine(w*.19f,h-5*d,w*.81f,h-5*d,p);}
            } else {
                float radius=(kind==2?8:kind==3?2:5)*d;
                bounds.set(d,d,w-d,h-d);c.drawRoundRect(bounds,radius,radius,p);
                p.setShader(null);p.setStyle(Paint.Style.STROKE);p.setStrokeWidth(d);p.setColor(withAlpha(color,kind==3?170:90));
                c.drawRoundRect(bounds,radius,radius,p);p.setStyle(Paint.Style.FILL);
                if(kind==3){
                    p.setStyle(Paint.Style.STROKE);p.setStrokeWidth(.75f*d);p.setColor(withAlpha(color,105));
                    bounds.set(5*d,5*d,w-5*d,h-5*d);c.drawRect(bounds,p);p.setStyle(Paint.Style.FILL);
                    p.setColor(color);diamond(c,5*d,5*d,2.7f*d);diamond(c,w-5*d,5*d,2.7f*d);
                    diamond(c,5*d,h-5*d,2.7f*d);diamond(c,w-5*d,h-5*d,2.7f*d);
                }else if(kind==4){
                    p.setColor(color);c.drawRect(d,7*d,4*d,h-7*d,p);
                    p.setColor(withAlpha(color,120));c.drawRect(7*d,d,w*.35f,2*d,p);
                } else {
                    p.setColor(color);c.drawRoundRect(d,8*d,4*d,h-8*d,1.5f*d,1.5f*d,p);
                }
            }
            // Countdown rail only on transient alert/status/briefing, no distracting flashing.
            if(kind==0||kind==2||kind==4){
                float x=kind==0?w*.18f:9*d,end=kind==0?w*.82f:w-9*d;
                p.setColor(withAlpha(color,55));c.drawRect(x,h-4*d,end,h-2*d,p);
                p.setColor(withAlpha(color,210));c.drawRect(x,h-4*d,x+(end-x)*Math.max(0f,1f-progress),h-2*d,p);
            }
            // Restrained traveling highlight on the banner's upper rule.
            if(kind==1 && progress>0f && progress<.4f){
                float x=w*(.13f+.74f*progress/.4f);
                p.setColor(withAlpha(color,220));c.drawRect(Math.max(w*.12f,x-10*d),d,Math.min(w*.88f,x+10*d),2*d,p);
            }
            p.setShader(null);
        }
        private void diamond(Canvas c,float x,float y,float r){path.reset();path.moveTo(x,y-r);path.lineTo(x+r,y);path.lineTo(x,y+r);path.lineTo(x-r,y);path.close();c.drawPath(path,p);}
    }

    private void clearOverlay(){
        generation++;ui.removeCallbacksAndMessages(null);
        if(lifetime!=null){lifetime.cancel();lifetime.removeAllUpdateListeners();lifetime=null;}
        View old=overlay;overlay=null;
        if(old!=null){old.animate().withEndAction(null).cancel();try{activity.getWindowManager().removeViewImmediate(old);}catch(IllegalArgumentException ignored){}}
    }
    void clear(){clearOverlay();if(dialog!=null)dialog.dismiss();}
}
