package org.hdrbridge;

import android.content.Context;
import android.graphics.*;
import android.graphics.drawable.*;
import android.view.*;
import android.widget.*;
import java.io.*;

final class FramePicker extends LinearLayout {
  private static BitmapRegionDecoder cards;
  private static final android.util.LruCache<Integer,Bitmap> tiles=new android.util.LruCache<>(6);

  private static Bitmap cardBitmap(int n) {
    Bitmap tile=tiles.get(n);
    if(tile==null) {
      int w=cards.getWidth()/6, h=cards.getHeight()/8;
      int x=n%6*w, y=n/6*h;
      tile=cards.decodeRegion(new Rect(x,y,x+w,y+h),null);
      if(tile!=null) tiles.put(n,tile);
    }
    return tile;
  }
  private static final Bitmap[] blur=new Bitmap[3];
  private final FramePrefs data;
  private final Options draft;
  private final Runnable changed;
  private final boolean settings;
  private boolean editing,pending;
  private int scrollX=-1;
  private final Runnable commit=this::flush;
  void flush() {
    if(!pending) return;
    removeCallbacks(commit);
    pending=false;
    changed.run();
  }
  private View icon(int kind,String description) {
    View v=new View(getContext()) {
      @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float unit=getResources().getDisplayMetrics().density;
        canvas.translate(getWidth()/2f-12*unit,getHeight()/2f-12*unit);
        canvas.scale(unit,unit);
        Paint p=new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setColor(fg); p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(2);
        p.setStrokeCap(Paint.Cap.ROUND); p.setStrokeJoin(Paint.Join.ROUND);
        Path path=new Path();
        if(kind==0) {
          path.moveTo(4,20); path.lineTo(5,15); path.lineTo(16,4); path.lineTo(20,8);
          path.lineTo(9,19); path.close(); path.moveTo(14,6); path.lineTo(18,10);
        } else if(kind==1) {
          path.moveTo(15,6); path.lineTo(9,12); path.lineTo(15,18);
        } else {
          canvas.drawArc(4,4,20,20,210,290,false,p);
          path.moveTo(4,3); path.lineTo(4,9); path.lineTo(10,9);
        }
        canvas.drawPath(path,p);
      }
    };
    v.setContentDescription(t(description));
    android.util.TypedValue attr=new android.util.TypedValue();
    if(getContext().getTheme().resolveAttribute(android.R.attr.selectableItemBackgroundBorderless,attr,true))
      v.setBackgroundResource(attr.resourceId);
    return v;
  }
  private final int fg, accent;
  private int dp(int v) { return Math.round(v*getResources().getDisplayMetrics().density); }
  private String t(String key) { return UiStrings.get(getContext(),key); }
  private TextView label(String s) {
    TextView v=new TextView(getContext());
    v.setText(s); v.setTextColor(fg); v.setTextSize(13); v.setGravity(Gravity.CENTER);
    return v;
  }
  private LinearLayout row() {
    LinearLayout r=new LinearLayout(getContext());
    r.setGravity(Gravity.CENTER_VERTICAL);
    addView(r,-1,-2);
    return r;
  }
  private boolean enabled() { return settings || draft.photoFrame; }
  FramePicker(Context ctx,FramePrefs data,boolean settings,Options draft,Runnable changed) {
    super(ctx);
    this.data=data; this.settings=settings; this.draft=draft; this.changed=changed;
    fg=ctx.getColor(settings ? R.color.button_text : R.color.preview_on_surface);
    accent=ctx.getColor(settings ? R.color.primary : R.color.preview_primary);
    setOrientation(VERTICAL);
    if(cards==null) try(InputStream in=ctx.getAssets().open("cards.jpg")) {
      cards=android.os.Build.VERSION.SDK_INT>=31 ? BitmapRegionDecoder.newInstance(in) : BitmapRegionDecoder.newInstance(in,false);
    } catch(IOException ignored) {}
    if(blur[0]==null) try(InputStream in=ctx.getAssets().open("blur.png")) {
      Bitmap strip=BitmapFactory.decodeStream(in);
      int size=strip.getHeight();
      for(int i=0;i<blur.length;i++) blur[i]=Bitmap.createBitmap(strip,i*size,0,size,size);
    } catch(IOException ignored) {}
    build();
  }
  private void refresh() { changed.run(); build(); }
  void build() {
    removeAllViews();
    Context c=getContext();
    if(!settings) {
      LinearLayout header=row();
      TextView title=label(t("Photo Frame"));
      title.setTextSize(14);
      title.setTypeface(Typeface.DEFAULT);
      title.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);
      title.setPadding(dp(6),0,0,0);
      header.addView(title,new LayoutParams(0,dp(40),1));
      View pencil=icon(editing?1:0,editing?"Photo Frame":"Parameters");
      pencil.setOnClickListener(v->{flush();editing=!editing;build();});
      header.addView(pencil,dp(48),dp(40));
    }
    boolean wide=settings && ((MainActivity)c).landscapeLayout();
    if(!editing) {
      int slots=settings?4:5;
      LinearLayout strip;
      if(FramePrefs.styles.length>4) {
        LinearLayout cardsRow=new LinearLayout(c) {
          @Override protected void onMeasure(int width,int height) {
            super.onMeasure(MeasureSpec.makeMeasureSpec(getLayoutParams().width,MeasureSpec.EXACTLY),height);
          }
        };
        cardsRow.setGravity(Gravity.CENTER_VERTICAL);
        HorizontalScrollView viewport=new HorizontalScrollView(c) {
          @Override protected void onMeasure(int width,int height) {
            int count=cardsRow.getChildCount();
            cardsRow.getLayoutParams().width=Math.round(MeasureSpec.getSize(width)*(float)count/slots);
            super.onMeasure(width,height);
          }
          @Override protected void onLayout(boolean changed,int l,int t,int r,int b) {
            super.onLayout(changed,l,t,r,b);
            int active=(enabled()?data.style:-1)+(settings?0:1);
            scrollTo(scrollX<0 ? Math.max(0,cardsRow.getChildAt(active).getRight()-getWidth()) : scrollX,0);
          }
          @Override protected void onScrollChanged(int x,int y,int oldX,int oldY) {
            super.onScrollChanged(x,y,oldX,oldY);
            scrollX=x;
          }
        };
        viewport.addView(cardsRow,-2,-2);
        addView(viewport,-1,-2);
        strip=cardsRow;
      } else strip=row();
      for(int i=settings ? 0 : -1;i<FramePrefs.styles.length;i++) {
        final int index=i;
        LinearLayout item=new LinearLayout(c);
        item.setOrientation(VERTICAL);
        item.setPadding(dp(3),dp(3),dp(3),dp(3));
        if(cards!=null) {
          int n=data.card(i);
          ImageView image=new ImageView(c);
          image.setImageBitmap(cardBitmap(n));
          image.setAdjustViewBounds(true);
          if(wide) image.setMaxHeight(dp(88));
          item.addView(image,-1,-2);
        }
        TextView name=label(t(i<0 ? "None":FramePrefs.styles[i]));
        name.setSingleLine(); name.setTextSize(11);
        item.addView(name,-1,dp(22));
        if((enabled()?data.style:-1)==i) {
          GradientDrawable border=UiStyle.shape(item,Color.TRANSPARENT,6);
          border.setStroke(dp(2),accent); item.setBackground(border);
        }
        item.setOnClickListener(v->{
          if(!settings) draft.photoFrame=index>=0;
          if(index>=0) data.style=index;
          refresh();
        });
        strip.addView(item,new LayoutParams(0,-2,1));
      }
      if(enabled() && FramePrefs.allowed[data.style].length>0) {
        LinearLayout colors=row();
        TextView background=label(t("Background"));
        background.setPadding(dp(6),0,dp(8),0);
        colors.addView(background,-2,dp(44));
        for(int bg:FramePrefs.allowed[data.style]) {
          ImageView chip=new ImageView(c);
          chip.setContentDescription(t(FramePrefs.backgrounds[bg]));
          GradientDrawable face=new GradientDrawable();
          face.setShape(GradientDrawable.OVAL);
          Drawable swatch=face;
          if(bg==1 || bg==2) face.setColor(bg==1 ? Color.WHITE : 0xff141414);
          else if(blur[0]!=null) {
            BitmapDrawable fill=new BitmapDrawable(getResources(),blur[bg==0 ? 0 : bg-2]);
            swatch=new LayerDrawable(new Drawable[]{fill,face});
          }
          face.setStroke(Math.max(1,dp(1)/2),(fg&0xffffff)|0x66000000);
          if(bg==data.bg[data.style]) {
            GradientDrawable ring=new GradientDrawable();
            ring.setShape(GradientDrawable.OVAL);
            ring.setStroke(dp(2),accent);
            chip.setBackground(new android.graphics.drawable.InsetDrawable(ring,dp(2)));
          }
          chip.setImageDrawable(swatch); chip.setPadding(dp(6),dp(6),dp(6),dp(6));
          chip.setScaleType(ImageView.ScaleType.FIT_XY);
          chip.setOnClickListener(v->{data.bg[data.style]=bg;refresh();});
          colors.addView(chip,dp(44),dp(44));
        }
      }
    }
    LinearLayout flags=settings ? row() : null;
    boolean landscape=getResources().getConfiguration().orientation==
        android.content.res.Configuration.ORIENTATION_LANDSCAPE;
    if(editing || settings) for(int i=0;i<2;i++) {
      final int n=i,bit=1<<i;
      LinearLayout r=settings ? flags : row();
      CheckBox check=new CheckBox(c);
      check.setText(t(i==0?"Camera":"Parameters")); check.setTextColor(fg);
      check.setChecked((data.hidden[data.style]&bit)==0);
      if(!settings) {
        r.setBaselineAligned(false);
        r.setPadding(0,i==0 ? 0 : dp(6),0,0);
        check.setTextSize(14);
        check.setTypeface(Typeface.DEFAULT);
        check.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);
      }
      r.addView(check,settings ? new LayoutParams(0,dp(44),1) : new LayoutParams(dp(132),-1));
      EditText input=new EditText(c);
      if(!settings) {
        input.setTextColor(fg);input.setHintTextColor((fg&0xffffff)|0x99000000);
        input.setHint(t("Auto"));input.setSingleLine();
        UiStyle.formField(input,landscape);
        input.setTextSize(14);
        input.setTypeface(Typeface.DEFAULT);
        input.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);
        r.setMinimumHeight(input.getMinHeight()+r.getPaddingTop());
        input.setEnabled(check.isChecked());input.setText(data.text[n]);
        input.addTextChangedListener(new android.text.TextWatcher(){
          public void beforeTextChanged(CharSequence s,int a,int b,int d){}
          public void onTextChanged(CharSequence s,int a,int b,int d){}
          public void afterTextChanged(android.text.Editable s){
            data.text[n]=s.toString().trim();
            pending=true;removeCallbacks(commit);postDelayed(commit,120);
          }
        });
        r.addView(input,new LayoutParams(0,input.getMinHeight(),1));
        View reset=icon(2,"Reset");
        reset.setOnClickListener(v->input.setText(""));
        r.addView(reset,dp(48),-1);
      }
      check.setOnCheckedChangeListener((b,on)->{
        if(on) data.hidden[data.style]&=~bit; else data.hidden[data.style]|=bit;
        input.setEnabled(on);
        if(pending) flush(); else changed.run();
        if(settings) build();
      });
    }
  }
}
