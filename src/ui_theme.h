#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
namespace shelf::theme {
inline COLORREF bg=RGB(23,26,32), panel=RGB(32,36,44), field=RGB(26,30,37),
    row=RGB(30,34,41), alternate=RGB(35,39,47), line=RGB(52,58,68),
    text=RGB(232,236,242), muted=RGB(154,165,180), accent=RGB(111,213,187),
    selected=RGB(40,71,68), hover=RGB(48,55,65);
inline void palette(int index,COLORREF custom=RGB(111,213,187)) {
    const COLORREF accents[]={RGB(111,213,187),RGB(184,151,255),RGB(108,178,255),RGB(246,184,96)};
    const COLORREF selections[]={RGB(40,71,68),RGB(61,46,89),RGB(36,60,91),RGB(78,57,32)};
    if(index<0 || index>4) index=0;
    accent=index==4?custom:accents[index]; selected=index==4?RGB(GetRValue(custom)/3,GetGValue(custom)/3,GetBValue(custom)/3):selections[index];
    const COLORREF backgrounds[]={RGB(23,26,32),RGB(27,23,36),RGB(21,27,38),RGB(33,26,21)};
    const COLORREF panels[]={RGB(32,36,44),RGB(38,32,49),RGB(29,38,53),RGB(45,35,27)};
    if(index==4) {
        bg=RGB(17+GetRValue(custom)/24,17+GetGValue(custom)/24,17+GetBValue(custom)/24);
        panel=RGB(26+GetRValue(custom)/20,26+GetGValue(custom)/20,26+GetBValue(custom)/20);
    } else { bg=backgrounds[index]; panel=panels[index]; }
    auto shift=[&](COLORREF c,int n) -> COLORREF { return RGB(GetRValue(c)+n,GetGValue(c)+n,GetBValue(c)+n); };
    field=shift(bg,3); row=shift(bg,7); alternate=shift(bg,12); line=shift(panel,20);
    hover=RGB(48,55,65); text=RGB(232,236,242); muted=RGB(154,165,180);
}
inline void button(const DRAWITEMSTRUCT& d,bool primary=false);
inline void gear(const DRAWITEMSTRUCT& d) {
    button(d);
    HDC dc=d.hDC; RECT r=d.rcItem;
    int x=(r.left+r.right)/2,y=(r.top+r.bottom)/2;
    POINT p[32]{};
    for(int i=0;i<32;++i) {
        double a=6.28318530718*i/32.0;
        double radius=(i%4==0 || i%4==3)?9.0:7.0;
        p[i]={x+static_cast<LONG>(radius*std::cos(a)),y+static_cast<LONG>(radius*std::sin(a))};
    }
    HBRUSH b=CreateSolidBrush(muted); HPEN pen=CreatePen(PS_SOLID,1,muted);
    auto ob=SelectObject(dc,b),op=SelectObject(dc,pen);
    Polygon(dc,p,32); auto center=CreateSolidBrush(panel); SelectObject(dc,center);
    Ellipse(dc,x-3,y-3,x+4,y+4);
    SelectObject(dc,ob); SelectObject(dc,op); DeleteObject(center); DeleteObject(b); DeleteObject(pen);
}
inline void fill(HDC dc,const RECT& r,COLORREF c) {
    HBRUSH b=CreateSolidBrush(c); FillRect(dc,&r,b); DeleteObject(b);
}
inline void label(HDC dc,RECT r,const wchar_t* textValue,COLORREF color,UINT flags=DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX) {
    SetBkMode(dc,TRANSPARENT); SetTextColor(dc,color); DrawTextW(dc,textValue,-1,&r,flags);
}
inline void button(const DRAWITEMSTRUCT& d,bool primary) {
    HDC dc=d.hDC; RECT r=d.rcItem; fill(dc,r,bg); InflateRect(&r,-1,-1);
    COLORREF color=(d.itemState&ODS_DISABLED)?panel:primary?selected:(d.itemState&ODS_SELECTED)?line:hover;
    HBRUSH b=CreateSolidBrush(color); HPEN pen=CreatePen(PS_SOLID,1,primary?accent:line);
    auto oldB=SelectObject(dc,b); auto oldP=SelectObject(dc,pen);
    RoundRect(dc,r.left,r.top,r.right,r.bottom,8,8);
    SelectObject(dc,oldB); SelectObject(dc,oldP); DeleteObject(b); DeleteObject(pen);
    wchar_t t[256]{}; GetWindowTextW(d.hwndItem,t,256);
    auto font=reinterpret_cast<HFONT>(SendMessageW(d.hwndItem,WM_GETFONT,0,0));
    auto oldF=font?SelectObject(dc,font):nullptr;
    label(dc,r,t,(d.itemState&ODS_DISABLED)?muted:primary?accent:text,DT_CENTER|DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS);
    if(oldF) SelectObject(dc,oldF);
}
}
