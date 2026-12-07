#pragma once
// Native rendering primitives. Dimensions are WPF device-independent pixels.
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <string_view>

namespace nativeui {
using Microsoft::WRL::ComPtr;
struct Palette {
    unsigned window,title,header,footer,border,text,secondary,muted,stripe,selected,button,hover,track,fill;
};
inline constexpr Palette Light{0xffffff,0xf2f2f3,0xf7f7f8,0xf5f5f6,0xd7d8dc,0x24252a,0x676970,0x96989d,0xf6f6f7,0xdceafe,0xf8f8f9,0xe8e9ec,0xdadde1,0x1680f2};
inline constexpr Palette Dark{0x1f1f20,0x39393a,0x242425,0x2a2a2b,0x464648,0xf2f2f3,0xc0c0c3,0x919196,0x29292b,0x344c64,0x363638,0x505054,0x4d4d50,0x5da6ff};
inline COLORREF rgb(unsigned c){return RGB((c>>16)&255,(c>>8)&255,c&255);}
inline UINT dpi(HWND w){auto d=GetDpiForWindow(w);return d?d:96;}
inline int px(HWND w,int n){return MulDiv(n,static_cast<int>(dpi(w)),96);}
inline float dip(HWND w,int n){return static_cast<float>(n)*96.0f/static_cast<float>(dpi(w));}
inline ComPtr<ID2D1Factory> d2d;
inline ComPtr<IDWriteFactory> dwrite;
inline ComPtr<IWICImagingFactory> wic;
inline bool initialize(){
    return SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,d2d.GetAddressOf()))&&
           SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),reinterpret_cast<IUnknown**>(dwrite.GetAddressOf())))&&
           SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(wic.GetAddressOf())));
}
inline void shutdown(){wic.Reset();dwrite.Reset();d2d.Reset();}
struct Canvas {
    ComPtr<ID2D1DCRenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> brush;
    float width{},height{};
    Canvas(HWND w,HDC dc,RECT r){
        if(!d2d||r.right<=r.left||r.bottom<=r.top)return;
        width=dip(w,r.right-r.left);height=dip(w,r.bottom-r.top);
        auto props=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE),
            static_cast<float>(dpi(w)),static_cast<float>(dpi(w)),
            D2D1_RENDER_TARGET_USAGE_GDI_COMPATIBLE);
        if(FAILED(d2d->CreateDCRenderTarget(&props,target.GetAddressOf()))||
           FAILED(target->BindDC(dc,&r))||
           FAILED(target->CreateSolidColorBrush(D2D1::ColorF(0u),brush.GetAddressOf()))){target.Reset();return;}
        target->BeginDraw();
    }
    ~Canvas(){if(target)target->EndDraw();}
    explicit operator bool()const{return target.Get()!=nullptr;}
    void color(unsigned c){brush->SetColor(D2D1::ColorF(c));}
    void fill(float l,float t,float r,float b,unsigned c){if(r<=l||b<=t)return;color(c);target->FillRectangle(D2D1::RectF(l,t,r,b),brush.Get());}
    void line(float x,float y,float x2,float y2,unsigned c){color(c);target->DrawLine(D2D1::Point2F(x,y),D2D1::Point2F(x2,y2),brush.Get(),1);}
    void rounded(float l,float t,float r,float b,float radius,unsigned c,unsigned border,bool outline){
        auto rect=D2D1::RoundedRect(D2D1::RectF(l,t,r,b),radius,radius);
        color(c);target->FillRoundedRectangle(rect,brush.Get());
        if(outline){color(border);target->DrawRoundedRectangle(rect,brush.Get(),1);}
    }
    void circle(float x,float y,float radius,unsigned c){color(c);target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x,y),radius,radius),brush.Get());}
    void text(std::wstring_view value,float l,float t,float r,float b,float size,unsigned c,
              DWRITE_TEXT_ALIGNMENT align=DWRITE_TEXT_ALIGNMENT_LEADING,bool bold=false){
        if(value.empty()||r<=l||b<=t)return;
        ComPtr<IDWriteTextFormat> fmt;
        if(FAILED(dwrite->CreateTextFormat(L"Segoe UI",nullptr,bold?DWRITE_FONT_WEIGHT_SEMI_BOLD:DWRITE_FONT_WEIGHT_NORMAL,
             DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,size,L"zh-CN",fmt.GetAddressOf())))return;
        fmt->SetTextAlignment(align);fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};ComPtr<IDWriteInlineObject> ellipsis;
        if(SUCCEEDED(dwrite->CreateEllipsisTrimmingSign(fmt.Get(),ellipsis.GetAddressOf())))fmt->SetTrimming(&trimming,ellipsis.Get());
        ComPtr<IDWriteTextLayout> layout;
        if(FAILED(dwrite->CreateTextLayout(value.data(),static_cast<UINT32>(value.size()),fmt.Get(),r-l,b-t,layout.GetAddressOf())))return;
        color(c);target->DrawTextLayout(D2D1::Point2F(l,t),layout.Get(),brush.Get(),D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    void icon(int id,float x,float y){
        auto resource=FindResourceW(nullptr,MAKEINTRESOURCEW(id),RT_RCDATA);
        if(!resource)return;
        auto memory=LoadResource(nullptr,resource);auto data=LockResource(memory);auto size=SizeofResource(nullptr,resource);
        if(!data||!size)return;
        ComPtr<IWICStream> stream;ComPtr<IWICBitmapDecoder> decoder;ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> converter;ComPtr<ID2D1Bitmap> bitmap;
        if(FAILED(wic->CreateStream(stream.GetAddressOf()))||
           FAILED(stream->InitializeFromMemory(static_cast<BYTE*>(data),size))||
           FAILED(wic->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,decoder.GetAddressOf()))||
           FAILED(decoder->GetFrame(0,frame.GetAddressOf()))||
           FAILED(wic->CreateFormatConverter(converter.GetAddressOf()))||
           FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))||
           FAILED(target->CreateBitmapFromWicBitmap(converter.Get(),bitmap.GetAddressOf())))return;
        target->DrawBitmap(bitmap.Get(),D2D1::RectF(x,y,x+20,y+20),1,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
};
}
