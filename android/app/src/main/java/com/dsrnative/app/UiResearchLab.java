package com.dsrnative.app;

import android.os.SystemClock;
import android.graphics.Bitmap;
import android.graphics.LinearGradient;
import android.graphics.Shader;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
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
    private static final String[] EXAMPLES = {"Artorias invadiu seu mundo!", "VITÓRIA", "Conexão estabelecida",
        "O espírito aliado retornou ao seu mundo.", "Um aliado entrou na sessão."};
    private static final int[] DEFAULT_COLORS = {0xFFC88C80, 0xFFD9BE82, 0xFFB7BD92, 0xFFC7B494, 0xFFA0B0B9};
    private static final String[] PALETTES = {"Automática", "Carmesim", "Ouro", "Esmeralda", "Azul glacial", "Violeta", "Prata"};
    private static final int[] COLORS = {0, 0xFFC88C80, 0xFFD9BE82, 0xFFB7BD92, 0xFFA0B0B9, 0xFFB4A1BA, 0xFFC9C8BF};
    private static final String[] ICONS = {"Automático", "Chama", "Coroa", "Escudo", "Pergaminho", "Bússola", "Sem ícone"};
    private static final int[] DURATIONS = {2, 4, 6, 10};
    private static final String[] MOTIONS = {"Fade cinematográfico", "Fade suave", "Sem animação"};
    private static final Typeface SERIF = Typeface.create("serif", Typeface.NORMAL);
    private static final Typeface SERIF_BOLD = Typeface.create("serif", Typeface.BOLD);
    private static final Typeface SANS = Typeface.create("sans-serif-medium", Typeface.NORMAL);

    private final GameActivity activity;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private EnhancedDialog dialog;
    private View overlay;
    private int type, duration = 1, palette, icon, motion, generation;
    private String draft = EXAMPLES[0];

    private final boolean gameplay;
    private final Handler noticeQueueHandler = new Handler(Looper.getMainLooper());
    private final java.util.ArrayDeque<Runnable> noticeQueue = new java.util.ArrayDeque<>();
    private boolean noticeRunning;

    UiResearchLab(GameActivity activity) { this(activity, false); }
    UiResearchLab(GameActivity activity, boolean gameplay) { this.activity = activity; this.gameplay = gameplay; }

    // Dedicated production instance; the developer preview remains independently gated.
    void gameplayNotice(int kind, String message, int palette, int glyph) {
        if (!gameplay || !allowed() || message == null || message.isEmpty()) return;
        final int seconds = kind == 1 ? 4 : 2;
        Runnable notice = () -> {
            show(kind, message, seconds, palette, glyph, 0);
            noticeQueueHandler.postDelayed(this::nextGameplayNotice, seconds * 1000L + 4200L);
        };
        if (noticeQueue.size() >= 8) noticeQueue.pollFirst();
        if (kind == 1) noticeQueue.addFirst(notice); else noticeQueue.addLast(notice);
        if (!noticeRunning) nextGameplayNotice();
    }
    private void nextGameplayNotice() {
        Runnable next = noticeQueue.pollFirst();
        noticeRunning = next != null && allowed();
        if (noticeRunning) next.run(); else noticeQueue.clear();
    }
    void clearGameplayNotices() {
        if (!gameplay) return;
        noticeQueueHandler.removeCallbacksAndMessages(null);
        noticeQueue.clear(); noticeRunning = false; clearOverlay();
    }

    void open() {
        if (gameplay || !allowed() || dialog != null) return;
        clearOverlay();
        LinearLayout body = column();
        body.addView(EnhancedDialog.text(activity,
            "REFORGED UI / LAB 03 · visual local, sem chamadas nativas do jogo.", 12, 0xFFB7AA92));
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
        return (gameplay || activity.developerActive()) && !activity.isFinishing() && !activity.isDestroyed();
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
        final boolean animate=selectedMotion!=2;
        // Keep the actual window root opaque; animate a child layer instead.
        // A root view alpha is not reliably composited for a separate panel window.
        FrameLayout root=new FrameLayout(activity);
        root.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS);
        FrameLayout scene=new FrameLayout(activity);
        root.addView(scene,new FrameLayout.LayoutParams(-1,-1));
        Ornament ornament=new Ornament(activity,kind,color);
        scene.addView(ornament,new FrameLayout.LayoutParams(-1,-1));
        LinearLayout content=column();
        scene.addView(content,new FrameLayout.LayoutParams(-1,-2,Gravity.CENTER_VERTICAL));

        int left=0,right=0,top=0,bottom=0;
        android.view.WindowInsets in=decor.getRootWindowInsets();
        if(Build.VERSION.SDK_INT>=28 && in!=null && in.getDisplayCutout()!=null) {
            left=in.getDisplayCutout().getSafeInsetLeft();right=in.getDisplayCutout().getSafeInsetRight();
            top=in.getDisplayCutout().getSafeInsetTop();bottom=in.getDisplayCutout().getSafeInsetBottom();
        }
        int available=Math.max(1,decor.getWidth()-left-right);
        int usableHeight=Math.max(1,decor.getHeight()-top-bottom);
        final int[] percents={54,68,29,43,32};
        final int[] widths={420,560,240,340,270};
        // Both a dp ceiling and a fraction of the actual game surface.
        int width=Math.max(1,Math.min(available-dp(12),Math.min(available*percents[kind]/100,dp(widths[kind]))));
        int base=kind==1?22:kind==2?12:kind==3?14:13;
        if(usableHeight<dp(330))base=Math.max(11,base-2);
        if(width<dp(180))base=Math.min(base,12);
        TextView main=label(message,base,kind==1?color:kind==0?0xFFE4D4C0:0xFFDDD1B9,
            kind==1?SERIF_BOLD:SERIF,kind==1||kind==3?Gravity.CENTER:Gravity.START);
        main.setTextSize(android.util.TypedValue.COMPLEX_UNIT_DIP,base);
        main.setMaxLines(kind==3?3:2);
        main.setEllipsize(TextUtils.TruncateAt.END);
        main.setBreakStrategy(android.text.Layout.BREAK_STRATEGY_SIMPLE);
        main.setShadowLayer(dp(1.6f),0,dp(1),0xFF000000);
        if(kind==1)main.setLetterSpacing(.025f);
        LinearLayout line=row();
        line.setGravity(Gravity.CENTER);
        int padX=kind==1?24:kind==0?17:kind==3?12:8;
        int padY=kind==1?9:kind==3?8:5;
        content.setPadding(dp(padX),dp(padY),dp(padX),dp(padY));

        if(kind==3) {
            // Small old-metal framed inscription, no heading or UI chrome.
            content.setGravity(Gravity.CENTER_HORIZONTAL);
            if(glyph>=0)content.addView(new Glyph(activity,glyph,color),new LinearLayout.LayoutParams(dp(19),dp(19)));
            content.addView(main,new LinearLayout.LayoutParams(-1,-2));
        } else {
            if(glyph>=0)addGlyph(line,glyph,color,kind==1?22:kind==0?20:15);
            LinearLayout.LayoutParams mp=new LinearLayout.LayoutParams(0,-2,1);
            if(glyph>=0)mp.leftMargin=dp(kind==1?7:5);
            line.addView(main,mp);content.addView(line,new LinearLayout.LayoutParams(-1,-2));
        }
        int maxHeight=Math.max(1,Math.min(dp(kind==1?72:kind==3?82:54),usableHeight*(kind==3?23:17)/100));
        content.measure(View.MeasureSpec.makeMeasureSpec(width,View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(maxHeight,View.MeasureSpec.AT_MOST));
        int height=Math.max(1,Math.min(maxHeight,content.getMeasuredHeight()));
        WindowManager.LayoutParams lp=new WindowManager.LayoutParams(width,height,
            WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
            WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE|WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE,
            PixelFormat.TRANSLUCENT);
        lp.token=decor.getWindowToken();
        if(kind==0){lp.gravity=Gravity.BOTTOM|Gravity.CENTER_HORIZONTAL;lp.y=bottom+Math.max(dp(16),usableHeight/7);}
        else if(kind==2){lp.gravity=Gravity.TOP|Gravity.RIGHT;lp.x=right+dp(10);lp.y=top+dp(12);}
        else if(kind==4){lp.gravity=Gravity.CENTER_VERTICAL|Gravity.LEFT;lp.x=left+dp(10);}
        else lp.gravity=Gravity.CENTER;

        try {
            scene.setAlpha(animate?0f:1f);
            activity.getWindowManager().addView(root,lp);
            overlay=root;
            // Explicit monotonic animation clock: not dependent on platform animator
            // duration scale or root ViewPropertyAnimator behavior. The chosen time
            // is the fully visible hold; fade-in and fade-out are additional.
            final long fadeIn=animate?(selectedMotion==0?(kind==1?850:650):400):0;
            final long fadeOut=animate?(selectedMotion==0?850:450):0;
            final long hold=seconds*1000L;
            final long total=fadeIn+hold+fadeOut;
            root.postOnAnimation(new Runnable(){
                long started=-1;
                @Override public void run(){
                    if(token!=generation||overlay!=root)return;
                    if(!allowed()){clearOverlay();return;}
                    long now=SystemClock.uptimeMillis();
                    if(started<0)started=now;
                    long elapsed=now-started;
                    if(elapsed>=total){clearOverlay();return;}
                    if(fadeIn>0&&elapsed<fadeIn){
                        scene.setAlpha(ease((float)elapsed/fadeIn));
                        root.postOnAnimation(this);
                    } else if(elapsed<fadeIn+hold){
                        scene.setAlpha(1f);
                        ui.postDelayed(this,Math.max(1,fadeIn+hold-elapsed));
                    } else if(fadeOut>0){
                        scene.setAlpha(1f-ease((float)(elapsed-fadeIn-hold)/fadeOut));
                        root.postOnAnimation(this);
                    } else clearOverlay();
                }
            });
        } catch(RuntimeException e) {
            android.util.Log.w("DSRNative","UI Research preview unavailable",e);
            clearOverlay();
        }
    }

    private static float ease(float t){t=Math.max(0f,Math.min(1f,t));return t*t*(3f-2f*t);}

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

    /** Original tiny heraldic glyphs, with a worn bronze/ink silhouette. */
    private static final class Glyph extends View {
        private final Paint p=new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path path=new Path();
        private final int kind,color;
        Glyph(Context c,int kind,int color){super(c);this.kind=kind;this.color=color;setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);}
        @Override protected void onDraw(Canvas c){
            super.onDraw(c);float scale=Math.min(getWidth(),getHeight())/48f;
            c.save();c.translate((getWidth()-48*scale)/2,(getHeight()-48*scale)/2);c.scale(scale,scale);
            p.setStrokeJoin(Paint.Join.ROUND);p.setStrokeCap(Paint.Cap.ROUND);
            p.setStyle(Paint.Style.FILL);p.setColor(withAlpha(color,210));
            if(kind==0){
                // Heraldic flame, rather than a modern warning triangle.
                path.reset();path.moveTo(24,3);path.cubicTo(33,15,26,18,35,23);
                path.cubicTo(43,35,32,44,24,44);path.cubicTo(9,44,5,31,15,19);
                path.cubicTo(14,29,22,27,20,18);path.cubicTo(18,12,24,9,24,3);path.close();c.drawPath(path,p);
                p.setColor(0xDD30201B);path.reset();path.moveTo(25,24);path.cubicTo(15,35,20,41,24,41);
                path.cubicTo(31,41,32,35,25,24);path.close();c.drawPath(path,p);
            } else if(kind==1){
                line(c,true,7,16,16,26,24,9,32,26,41,16,35,37,13,37,7,16);
                p.setColor(0xCC3C3021);c.drawRect(15,31,33,34,p);
            } else if(kind==2){
                path.reset();path.moveTo(24,5);path.lineTo(40,11);path.lineTo(37,29);
                path.quadTo(33,38,24,44);path.quadTo(15,38,11,29);path.lineTo(8,11);path.close();c.drawPath(path,p);
                p.setColor(0xDD393126);c.drawRect(22,12,26,35,p);c.drawRect(15,19,33,23,p);
            } else if(kind==3){
                c.drawRoundRect(12,8,36,39,3,3,p);c.drawOval(9,5,17,14,p);c.drawOval(31,34,39,43,p);
                p.setColor(0xDD3C3123);p.setStrokeWidth(2);c.drawLine(17,17,31,17,p);c.drawLine(17,23,31,23,p);c.drawLine(17,29,28,29,p);
            } else {
                p.setStyle(Paint.Style.STROKE);p.setStrokeWidth(2);c.drawCircle(24,24,17,p);
                p.setStyle(Paint.Style.FILL);line(c,true,24,5,29,19,43,24,29,29,24,43,19,29,5,24,19,19,24,5);
                p.setColor(0xDD3C3123);c.drawCircle(24,24,3,p);
            }
            c.restore();
        }
        private void line(Canvas c,boolean close,float... xy){path.reset();path.moveTo(xy[0],xy[1]);for(int i=2;i<xy.length;i+=2)path.lineTo(xy[i],xy[i+1]);if(close)path.close();c.drawPath(path,p);}
    }

    /** Static aged-metal / smoky-ink backdrop, generated once per panel size. */
    private static final class Ornament extends View {
        private final Paint p=new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path path=new Path();
        private final int kind,color;
        private Bitmap plate;
        Ornament(Context c,int kind,int color){super(c);this.kind=kind;this.color=color;}
        @Override protected void onSizeChanged(int w,int h,int oldw,int oldh){
            super.onSizeChanged(w,h,oldw,oldh);
            if(plate!=null){plate.recycle();plate=null;}
            if(w<=0||h<=0)return;
            // Cap backing resolution; geometry is deliberately weathered and soft.
            float scale=Math.min(1f,960f/Math.max(w,h));
            int bw=Math.max(1,Math.round(w*scale)),bh=Math.max(1,Math.round(h*scale));
            plate=Bitmap.createBitmap(bw,bh,Bitmap.Config.ARGB_8888);
            Canvas c=new Canvas(plate);c.scale(scale,scale);
            float d=getResources().getDisplayMetrics().density;
            float edge=kind==0||kind==1?.18f:.08f;
            p.setStyle(Paint.Style.FILL);
            if(kind==0||kind==1||kind==2){
                p.setShader(new LinearGradient(0,0,w,0,new int[]{0x00100D09,0xB5100C09,0xE00A0806,0xB5100C09,0x00100D09},
                    new float[]{0,edge,.5f,1-edge,1},Shader.TileMode.CLAMP));
                c.drawRect(0,0,w,h,p);p.setShader(null);
            }else{
                p.setShader(new LinearGradient(0,0,0,h,new int[]{0xE8272016,0xED100D0A,0xE820190F},null,Shader.TileMode.CLAMP));
                c.drawRect(d,d,w-d,h-d,p);p.setShader(null);
            }
            // Deterministic sparse patina, no per-frame random work or texture uploads.
            java.util.Random random=new java.util.Random(631L+kind);
            int flecks=Math.min(850,Math.max(40,(int)(w*h/(d*d*18))));
            for(int i=0;i<flecks;i++){
                float x=random.nextFloat()*w,y=random.nextFloat()*h;
                float envelope=(kind<=2)?Math.min(1f,Math.min(x,w-x)/Math.max(1,w*edge)):1f;
                p.setColor(withAlpha(i%3==0?color:0xFF8E7352,(int)((6+random.nextInt(15))*envelope)));
                c.drawRect(x,y,x+d*(.3f+random.nextFloat()),y+d*.5f,p);
            }
            float inset=kind<=2?w*edge:3*d;
            p.setStrokeWidth(Math.max(.65f,d*.7f));p.setColor(withAlpha(color,125));
            if(kind==0||kind==1){
                // Hairline engraved rules, fading toward both ends; no countdown rail.
                p.setShader(new LinearGradient(0,0,w,0,new int[]{0,withAlpha(color,140),withAlpha(color,185),withAlpha(color,140),0},
                    new float[]{0,.22f,.5f,.78f,1},Shader.TileMode.CLAMP));
                c.drawLine(inset,d,w-inset,d,p);c.drawLine(inset,h-d,w-inset,h-d,p);
                p.setShader(null);
                if(kind==1){p.setColor(withAlpha(color,125));diamond(c,inset,h/2,2*d);diamond(c,w-inset,h/2,2*d);}
            } else if(kind==3||kind==4){
                p.setStyle(Paint.Style.STROKE);p.setColor(withAlpha(color,150));
                c.drawRect(1.5f*d,1.5f*d,w-1.5f*d,h-1.5f*d,p);
                p.setColor(withAlpha(color,65));c.drawRect(4*d,4*d,w-4*d,h-4*d,p);
                p.setStyle(Paint.Style.FILL);p.setColor(withAlpha(color,175));
                diamond(c,3*d,3*d,2*d);diamond(c,w-3*d,3*d,2*d);
                diamond(c,3*d,h-3*d,2*d);diamond(c,w-3*d,h-3*d,2*d);
            }else{
                p.setColor(withAlpha(color,75));c.drawLine(w*.18f,h-d,w*.88f,h-d,p);
            }
        }
        @Override protected void onDraw(Canvas c){
            super.onDraw(c);if(plate==null||plate.isRecycled())return;
            p.setShader(null);p.setStyle(Paint.Style.FILL);p.setColor(Color.WHITE);p.setFilterBitmap(true);
            c.drawBitmap(plate,null,new RectF(0,0,getWidth(),getHeight()),p);
        }
        @Override protected void onDetachedFromWindow(){super.onDetachedFromWindow();plate=null;}
        private void diamond(Canvas c,float x,float y,float r){path.reset();path.moveTo(x,y-r);path.lineTo(x+r,y);path.lineTo(x,y+r);path.lineTo(x-r,y);path.close();c.drawPath(path,p);}
    }

    private void clearOverlay(){
        generation++;ui.removeCallbacksAndMessages(null);
        View old=overlay;overlay=null;
        if(old!=null){try{activity.getWindowManager().removeViewImmediate(old);}catch(IllegalArgumentException ignored){}}
    }
    void clear(){clearOverlay();if(dialog!=null)dialog.dismiss();}
}
