#pragma once
namespace {
struct FramePicker {
  AppState* s;
  FramePreferences* prefs;
  bool settings, editing=false, initializing=true;
  HWND w{};
  Microsoft::WRL::ComPtr<IStream> cardStream, blurStream;
  std::unique_ptr<Gdiplus::Bitmap> cards, blur;
  static constexpr int overflow=FramePreferences::count-4;
  int offset=0, wheel=0;
  void scroll(int delta) {
    int next=std::clamp(offset+delta,0,overflow);
    if(next!=offset) { offset=next; refresh(); }
  }
  static LRESULT CALLBACK track(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR) {
    if(msg==WM_MOUSEMOVE) {
      TRACKMOUSEEVENT e{sizeof(e),TME_LEAVE,h,0};
      TrackMouseEvent(&e);
      if(!GetPropW(h,L"Hot")) { SetPropW(h,L"Hot",HANDLE(1)); InvalidateRect(h,nullptr,FALSE); }
    } else if(msg==WM_MOUSELEAVE) { RemovePropW(h,L"Hot");InvalidateRect(h,nullptr,FALSE); }
    return DefSubclassProc(h,msg,wp,lp);
  }
  static constexpr const wchar_t* backgrounds[]={L"Blur",L"White",L"Charcoal",L"Light blur",L"Dark blur"};
  int px(int x) const { return MulDiv(x,GetDpiForWindow(w),96); }
  HWND child(int id) const { return GetDlgItem(w,id); }
  HWND add(int id,const wchar_t* name,int x,int y,int width,int height,DWORD style=BS_OWNERDRAW,bool edit=false) {
    auto h=CreateWindowExW(0,edit?L"EDIT":L"BUTTON",name,WS_CHILD|WS_VISIBLE|WS_TABSTOP|style,
        px(x),px(y),px(width),px(height),w,reinterpret_cast<HMENU>(INT_PTR(id)),nullptr,nullptr);
    SendMessageW(h,WM_SETFONT,reinterpret_cast<WPARAM>(ui::label_font(s->font, s->cjk_font)),TRUE);
    SetWindowTheme(h,s->dark?L"DarkMode_Explorer":L"Explorer",nullptr);
    if(!edit && id>=130) SetWindowSubclass(h,track,1,0);
    return h;
  }
  static void load(const wchar_t* name,Microsoft::WRL::ComPtr<IStream>& stream,std::unique_ptr<Gdiplus::Bitmap>& image) {
    auto r=FindResourceW(nullptr,name,RT_RCDATA);
    if(r && SUCCEEDED(CreateStreamOnHGlobal(nullptr,TRUE,&stream))) {
      stream->Write(LockResource(LoadResource(nullptr,r)),SizeofResource(nullptr,r),nullptr);
      stream->Seek({},STREAM_SEEK_SET,nullptr);
      image.reset(Gdiplus::Bitmap::FromStream(stream.Get()));
    }
  }
  static constexpr int buttonSize=30;
  int headerHeight() const { return buttonSize+px(8); }
  int backgroundTop() const { return headerHeight()+px(96); }
  RECT field(int i) const {
    const int top=headerHeight()+i*(buttonSize+px(6));
    return {px(148),top,px(462)-buttonSize,top+buttonSize};
  }
  void init() {
    load(L"FRAME_CARDS",cardStream,cards);
    load(L"FRAME_BLUR",blurStream,blur);
    int width=settings?100:92;
    if(overflow>0) {
      offset=enabled()?std::max(0,prefs->style-3):0;
      for(int i=0;i<2;++i) {
        auto arrow=add(160+i,i?L">":L"<",0,0,24,36);
        MoveWindow(arrow,i?px(settings?382:454):0,settings?px(24):headerHeight()+px(18),px(24),px(36),FALSE);
      }
    }
    for(int i=settings?1:0;i<5;++i) {
      auto card=add(100+i,L"",0,0,width-4,settings?96:90);
      SetWindowPos(card,nullptr,px((settings?3:10)+(i-int(settings))*width),settings?px(3):headerHeight(),
                   0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
    }
    for(int i=0;i<5;++i) {
      auto chip=add(110+i,ui::tr(backgrounds[i]),0,0,36,36);
      if(!settings) MoveWindow(chip,px(110+40*i),backgroundTop(),px(36),px(36),FALSE);
    }
    hdrbridge::ConversionOptions o;
    if(!settings) {
      frame_config(s,s->input,o);
      auto pencil=add(130,L"✎",0,0,30,30);
      MoveWindow(pencil,px(468)-buttonSize,px(4),buttonSize,buttonSize,FALSE);
    }
    for(int i=0;i<2;++i) {
      const int y=settings?148:40;
      add(120+i,ui::tr(i?L"Parameters":L"Camera"),settings?12+194*i:12,y,settings?188:132,30,BS_AUTOCHECKBOX);
      if(!settings) {
        auto h=add(140+i,widen(i?o.frame_caption2:o.frame_caption1).c_str(),148,y,278,30,ES_AUTOHSCROLL,true);
        SendMessageW(h,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(ui::tr(L"Auto")));
        add(150+i,L"↺",432,y,30,30);
        const auto r=field(i);
        HDC dc=GetDC(h);
        auto old=SelectObject(dc,reinterpret_cast<HFONT>(SendMessageW(h,WM_GETFONT,0,0)));
        TEXTMETRICW metrics{};
        GetTextMetricsW(dc,&metrics);
        SelectObject(dc,old);
        ReleaseDC(h,dc);
        const int height=std::clamp(int(metrics.tmHeight),1,28);
        MoveWindow(child(120+i),px(12),r.top,px(132),30,FALSE);
        MoveWindow(h,r.left+px(4),r.top+(30-height)/2,r.right-r.left-2*px(4),height,FALSE);
        MoveWindow(child(150+i),px(468)-buttonSize,r.top,buttonSize,buttonSize,FALSE);
      }
    }
    initializing=false;
    refresh();
  }
  bool enabled() const { return settings || s->photo_frame_enabled; }
  void refresh() {
    int k=prefs->style;
    const auto& layout=FramePreferences::layouts[k];
    for(int i=settings?1:0;i<5;++i) {
      const int index=i+offset-1;
      SetWindowTextW(child(100+i),ui::tr(index<0?L"None":FramePreferences::layouts[index].name));
      ShowWindow(child(100+i),editing?SW_HIDE:SW_SHOWNA);
    }
    if(overflow>0) {
      ShowWindow(child(160),!editing && offset>0?SW_SHOWNA:SW_HIDE);
      ShowWindow(child(161),!editing && offset<overflow?SW_SHOWNA:SW_HIDE);
    }
    for(int i=0;i<5;++i) {
      if(settings) SetWindowPos(child(110+i),nullptr,px(110+40*(i-layout.first)),px(104),0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
      bool visible=!editing && enabled() && i>=layout.first && i<layout.first+layout.count;
      ShowWindow(child(110+i),visible?SW_SHOWNA:SW_HIDE);
    }
    for(int i=0;i<2;++i) {
      if(settings) SetWindowPos(child(120+i),nullptr,px(12+194*i),px(layout.count?148:104),0,0,
                                SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
      bool on=!(prefs->hidden[k]&(1<<i));
      SendMessageW(child(120+i),BM_SETCHECK,on?BST_CHECKED:BST_UNCHECKED,0);
      ShowWindow(child(120+i),settings||editing?SW_SHOWNA:SW_HIDE);
      if(!settings) {
        EnableWindow(child(140+i),on);
        for(int n:{140,150}) ShowWindow(child(n+i),editing?SW_SHOWNA:SW_HIDE);
      }
    }
    if(!settings) SetWindowPos(w,nullptr,0,0,px(480),editing ? field(1).bottom+px(10) :
                                backgroundTop()+px(enabled() && layout.count ? 48 : 4),
                                SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOZORDER);
    RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
  }
  void apply() {
    if(settings) SendMessageW(GetParent(w),WM_COMMAND,9901,0);
    else {
      if(s->editing_task<0) prefs->save();
      sync_frame(s);
      s->edit_workbench->set_frame_preview(s->photo_frame_enabled);
      update_mode_ui(s,false);
    }
  }
  void change_text() {
    KillTimer(w,1);
    auto text=[&](int id) {
      auto v=control_text(child(id));
      auto start=v.find_first_not_of(L" \t\r\n");
      return start==v.npos?std::string{}:narrow(v.substr(start,v.find_last_not_of(L" \t\r\n")-start+1));
    };
    FrameText value{source_stamp(s->input),text(140),text(141)};
    if(s->editing_task>=0) s->task_text=value;
    else if(!s->input.empty()) s->captions[s->input]=value;
    sync_frame(s);
  }
  void command(int id,int code) {
    if(initializing) return;
    if((id==140 || id==141) && code==EN_CHANGE) { SetTimer(w,1,120,nullptr); return; }
    if(code!=BN_CLICKED) return;
    if(id==150 || id==151) { SetWindowTextW(child(id-10),L"");return; }
    if(id==160 || id==161) { scroll(id==160?-1:1); return; }
    if(id==130) {
      if(editing) change_text();
      editing=!editing;
      refresh();return;
    }
    if(id>=100 && id<=104) {
      const int index=id-101+offset;
      if(!settings) s->photo_frame_enabled=index>=0;
      if(index>=0) prefs->style=index;
    } else if(id>=110 && id<115) prefs->bg[prefs->style]=id-110;
    else if(id==120 || id==121) prefs->hidden[prefs->style]^=1<<(id-120);
    else return;
    refresh();
    apply();
  }
  void draw(DRAWITEMSTRUCT& d) {
    auto dc=d.hDC; RECT r=d.rcItem;
    int id=d.CtlID, k=prefs->style;
    auto selected=s->dark?RGB(109,190,255):RGB(0,104,180);
    FillRect(dc,&r,s->surface_brush);
    if(id>=130) {
      namespace icons=hdrbridge::desktop::icons;
      const bool down=d.itemState&ODS_SELECTED, hot=GetPropW(d.hwndItem,L"Hot")!=nullptr;
      const int dpi=id>=160 ? GetDpiForWindow(w) : 96;
      const auto fill=down?(s->dark?RGB(65,73,84):RGB(211,220,230)):
                      hot?(s->dark?RGB(49,55,64):RGB(231,236,242)):s->surface_color;
      auto old=SelectObject(dc,GetStockObject(DC_BRUSH));
      auto pen=SelectObject(dc,GetStockObject(DC_PEN));
      SetDCBrushColor(dc,fill);
      SetDCPenColor(dc,s->dark?RGB(68,73,81):RGB(209,215,222));
      RoundRect(dc,0,0,r.right,r.bottom,px(8),px(8));
      SelectObject(dc,pen); SelectObject(dc,old);
      if(id>=160 || (id==130 && editing)) icons::draw_lucide_chevron(dc,r,s->text_color,id==161,dpi);
      else if(id!=130) icons::draw_lucide_reset(dc,r,s->text_color,dpi);
      else {
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.TranslateTransform(float(r.right)/2,float(r.bottom)/2);
        g.ScaleTransform(.875f,.875f);
        auto p=icons::make_pen(s->text_color,24,dpi);
        Gdiplus::Point pts[]={{-8,8},{-7,3},{4,-8},{8,-4},{-3,7}};
        g.DrawPolygon(p.get(),pts,5);
        g.DrawLine(p.get(),2,-6,6,-2);
      }
      return;
    }
    if(id>=110 && id<115) {
      Gdiplus::Graphics g(dc);
      g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      const auto color=[](COLORREF c){return Gdiplus::Color(GetRValue(c),GetGValue(c),GetBValue(c));};
      float diameter=float(std::min(r.right,r.bottom)-px(12));
      float x=(r.right-diameter)*.5f, y=(r.bottom-diameter)*.5f;
      const int bg=id-110;
      if(bg==1 || bg==2) {
        Gdiplus::SolidBrush face(color(bg==1?RGB(255,255,255):RGB(20,20,20)));
        g.FillEllipse(&face,x,y,diameter,diameter);
      } else if(blur) {
        const float size=float(blur->GetHeight());
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        g.DrawImage(blur.get(),Gdiplus::RectF(x,y,diameter,diameter),size*(bg==0?0:bg-2),0.f,size,size,Gdiplus::UnitPixel);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeDefault);
      }
      Gdiplus::Pen edge(color(s->muted_text_color),1.f);
      g.DrawEllipse(&edge,x,y,diameter,diameter);
      if(prefs->bg[k]==id-110) {
        const float gap=float(px(3));
        Gdiplus::Pen ring(color(selected),float(px(2)));
        g.DrawEllipse(&ring,x-gap,y-gap,diameter+2*gap,diameter+2*gap);
      }
      return;
    }
    if(id>=100 && id<=104) {
      int i=id-101+offset;
      int n=prefs->card(i);
      if(cards) {
        Gdiplus::Graphics g(dc);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        const int cw=cards->GetWidth()/6, ch=cards->GetHeight()/8, inset=cw/144;
        g.DrawImage(cards.get(),Gdiplus::Rect(px(4),px(4),int(r.right)-px(8),MulDiv(int(r.right)-px(8),7,9)),n%6*cw+inset,n/6*ch+inset,cw-2*inset,ch-2*inset,Gdiplus::UnitPixel);
      }
      if(i==(enabled()?k:-1)) {
        auto b=CreateSolidBrush(selected);
        FrameRect(dc,&r,b); InflateRect(&r,-1,-1);FrameRect(dc,&r,b);DeleteObject(b);
      }
      r.top=px(settings?70:64);
    }
    SetBkMode(dc,TRANSPARENT); SetTextColor(dc,s->text_color);
    auto label=control_text(d.hwndItem);
    DrawTextW(dc,label.c_str(),-1,&r,DT_SINGLELINE|DT_VCENTER|DT_CENTER);
  }
  static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    auto self=reinterpret_cast<FramePicker*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if(msg==WM_CREATE) {
      self=static_cast<FramePicker*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
      SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
      self->w=w;
      self->init();
      return 0;
    }
    if(!self) return DefWindowProcW(w,msg,wp,lp);
    auto s=self->s;
    switch(msg) {
    case WM_MOUSEWHEEL:case WM_MOUSEHWHEEL:
      if(overflow>0 && !self->editing) {
        self->wheel+=(msg==WM_MOUSEWHEEL?-1:1)*GET_WHEEL_DELTA_WPARAM(wp);
        self->scroll(self->wheel/WHEEL_DELTA);
        self->wheel%=WHEEL_DELTA;
        return 0;
      }
      break;
    case WM_ACTIVATE:
      if(!self->settings && LOWORD(wp)==WA_INACTIVE) {
        if(self->editing) { self->change_text(); self->editing=false; }
        PostMessageW(w,WM_CLOSE,0,0);
      }
      break;
    case WM_DESTROY:
      if(!self->settings) {
        if(self->editing && s->frame_popup==w) self->change_text();
        s->frame_popup=nullptr;
      }
      break;
    case WM_NCDESTROY:
      SetWindowLongPtrW(w,GWLP_USERDATA,0);delete self;break;
    case WM_COMMAND:self->command(LOWORD(wp),HIWORD(wp));return 0;
    case WM_TIMER:self->change_text();return 0;
    case WM_DRAWITEM:self->draw(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));return TRUE;
    case WM_CTLCOLOREDIT:case WM_CTLCOLORSTATIC:case WM_CTLCOLORBTN:
      SetBkColor(HDC(wp),s->surface_color); SetTextColor(HDC(wp),s->text_color);
      return reinterpret_cast<LRESULT>(s->surface_brush);
    case WM_ERASEBKGND: {
      RECT r{};GetClientRect(w,&r);FillRect(HDC(wp),&r,s->surface_brush);return TRUE;
    }
    case WM_PAINT: {
      PAINTSTRUCT ps{};auto dc=BeginPaint(w,&ps);
      auto old=SelectObject(dc,ui::label_font(s->font, s->cjk_font));
      SetTextColor(dc,s->text_color);SetBkMode(dc,TRANSPARENT);
      if(!self->settings) {
        RECT title{self->px(14),0,self->px(462)-buttonSize,self->headerHeight()};
        DrawTextW(dc,ui::tr(L"Photo Frame"),-1,&title,DT_LEFT|DT_SINGLELINE|DT_VCENTER);
      }
      if(self->editing) {
        auto pen=SelectObject(dc,GetStockObject(DC_PEN));
        auto brush=SelectObject(dc,s->surface_brush);
        SetDCPenColor(dc,s->dark?RGB(68,73,81):RGB(209,215,222));
        for(int i=0;i<2;++i) {
          auto r=self->field(i);
          RoundRect(dc,r.left,r.top,r.right,r.bottom,10,10);
        }
        SelectObject(dc,brush); SelectObject(dc,pen);
      }
      if(!self->editing && self->enabled() && FramePreferences::layouts[self->prefs->style].count) {
        auto t=ui::tr(L"Background");
        TextOutW(dc,self->px(12),self->settings?self->px(112):self->backgroundTop()+self->px(8),t,lstrlenW(t));
      }
      SelectObject(dc,old);EndPaint(w,&ps);return 0;
    }
    }
    return DefWindowProcW(w,msg,wp,lp);
  }
  static HWND create(AppState* s,FramePreferences* p,HWND owner,bool settings,int x,int y) {
    WNDCLASSW wc{};wc.lpfnWndProc=proc;wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpszClassName=L"HDRBridgeFramePicker";wc.hCursor=LoadCursor(nullptr,IDC_ARROW);
    RegisterClassW(&wc);
    const int dpi=GetDpiForWindow(owner);
    auto data=new FramePicker{s,p,settings};
    return CreateWindowExW(settings?WS_EX_CONTROLPARENT:WS_EX_TOOLWINDOW,wc.lpszClassName,L"",
        WS_CLIPCHILDREN|(settings?WS_CHILD:WS_POPUP|WS_BORDER),x,y,
        MulDiv(settings?406:480,dpi,96),MulDiv(settings?230:190,dpi,96),owner,nullptr,wc.hInstance,data);
  }
};
void open_frame_popup(AppState* s,HWND anchor) {
  if(s->frame_popup || s->active_format==6) return;
  RECT a{};GetWindowRect(anchor,&a);
  MONITORINFO mi{sizeof(mi)};
  GetMonitorInfoW(MonitorFromWindow(anchor,MONITOR_DEFAULTTONEAREST),&mi);
  auto& prefs=s->editing_task>=0?s->task_frame:s->frame_defaults;
  auto w=FramePicker::create(s,&prefs,s->window,false,0,0);
  if(!w) return;
  s->frame_popup=w;
  SetPropW(w,L"FramePopup",HANDLE(1));
  RECT r{};GetWindowRect(w,&r);
  SetWindowPos(w,HWND_TOP,std::max(mi.rcWork.left,a.right-r.right),std::min(a.bottom+4,mi.rcWork.bottom-r.bottom),0,0,SWP_NOSIZE|SWP_SHOWWINDOW);
}
}
