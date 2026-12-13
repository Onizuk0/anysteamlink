#include "ui/host_ui.hpp"
#include <algorithm>
#include <cmath>
#include <png.h>
#include <cctype>
#include <filesystem>
#include <cstdio>

namespace asl {
namespace {
constexpr SDL_Color orange{225,134,54,255};
bool inside(SDL_Rect rect,int x,int y) {
    const SDL_Point point{x,y};
    return SDL_PointInRect(&point,&rect);
}
void erase_last(std::string& text) {
    if (text.empty()) return;
    auto i=text.size()-1;
    while (i && (uint8_t(text[i])&0xc0)==0x80) --i;
    text.resize(i);
}
}
HostUI::Theme HostUI::palette(bool light) const {
    if (light) return {{235,236,240,255},{252,252,253,255},{246,247,249,255},{233,235,239,255},
                       {223,225,230,255},{20,21,26,255},{87,91,103,255},{255,255,255,255},{17,19,25,30}};
    return {{13,14,17,255},{24,25,30,255},{33,35,42,255},{45,48,56,255},
            {60,63,72,255},{248,248,250,255},{166,170,182,255},{19,20,23,255},{0,0,0,100}};
}

void HostUI::fill(SDL_Rect r, SDL_Color c) {
    SDL_SetRenderDrawColor(ren_, c.r,c.g,c.b,c.a);
    SDL_RenderFillRect(ren_, &r);
}

SDL_Texture* HostUI::round_mask(int radius) {
    auto& texture=round_masks_[radius];
    if (texture) return texture.get();

    // Integrate the covered width over eight subpixel rows, then mirror the quarter circle.
    constexpr int samples=8;
    const int diameter=radius*2;
    std::vector<uint8_t> rgba(size_t(diameter)*diameter*4,255);
    for (int y=0;y<radius;++y) {
        std::array<double,samples> edges{};
        for (int sample=0;sample<samples;++sample) {
            const double dy=radius-y-(sample+.5)/samples;
            edges[sample]=radius-std::sqrt(double(radius)*radius-dy*dy);
        }
        for (int x=0;x<radius;++x) {
            double covered=0;
            for (const double edge:edges) covered+=std::clamp(x+1.-edge,0.,1.);
            const auto alpha=uint8_t(std::lround(covered*255/samples));
            for (int row:{y,diameter-1-y})
                for (int col:{x,diameter-1-x})
                    rgba[(size_t(row)*diameter+col)*4+3]=alpha;
        }
    }
    texture=upload_image(rgba.data(),diameter,diameter,diameter*4);
    return texture.get();
}

void HostUI::round(SDL_Rect r, int radius, SDL_Color c) {
    if (r.w<=0 || r.h<=0) return;
    radius=std::clamp(radius,0,std::min(r.w,r.h)/2);
    if (!radius) {fill(r,c);return;}

    auto* mask=round_mask(radius);
    if (!mask) {fill(r,c);return;}
    const SDL_Rect strips[]{
        {r.x+radius,r.y,r.w-2*radius,r.h},
        {r.x,r.y+radius,radius,r.h-2*radius},
        {r.x+r.w-radius,r.y+radius,radius,r.h-2*radius}
    };
    SDL_SetRenderDrawColor(ren_,c.r,c.g,c.b,c.a);
    SDL_RenderFillRects(ren_,strips,std::size(strips));

    SDL_SetTextureColorMod(mask,c.r,c.g,c.b);
    SDL_SetTextureAlphaMod(mask,c.a);
    for (int row=0;row<2;++row) {
        for (int col=0;col<2;++col) {
            const SDL_Rect src{col*radius,row*radius,radius,radius};
            const SDL_Rect dst{r.x+col*(r.w-radius),r.y+row*(r.h-radius),radius,radius};
            SDL_RenderCopy(ren_,mask,&src,&dst);
        }
    }
}

void HostUI::card(SDL_Rect r, SDL_Color color, int radius, bool floating) {
    if (floating) for (int spread : {13, 9, 5, 2}) {
        auto shadow = t_.shadow;
        shadow.a /= 4;
        round({r.x-spread, r.y+8-spread, r.w+2*spread, r.h+2*spread}, radius+spread, shadow);
    }
    round(r, radius, t_.border);
    round({r.x+1,r.y+1,r.w-2,r.h-2}, radius-1, color);
}

TTF_Font* HostUI::localized_font(TTF_Font* font, size_t language) const {
    const auto it=std::find(fonts_.begin(),fonts_.end(),font);
    if (it==fonts_.end()) return font;
    auto* localized=locale_fonts_[language][it-fonts_.begin()];
    return localized?localized:font;
}

void HostUI::text(TTF_Font* font, const std::string& value, int x, int y, SDL_Color color, int width, bool center,
                  std::optional<size_t> language) {
    if (value.empty() || !font) return;
    font=localized_font(font,language.value_or(language_));
    std::string visible = value;
    if (width > 0) {
        int w = 0;
        auto shortened = visible;
        TTF_SizeUTF8(font, visible.c_str(), &w, nullptr);
        if (w > width) {
            while (!shortened.empty() && w > width) {
                erase_last(shortened);
                visible = shortened + "…";
                TTF_SizeUTF8(font, visible.c_str(), &w, nullptr);
            }
        }
    }
    if (text_cache_.size() >= 300) {
        for (auto& [_, img] : text_cache_) SDL_DestroyTexture(img.texture);
        text_cache_.clear();
    }
    const std::string key = std::to_string(reinterpret_cast<uintptr_t>(font)) + "/" +
        std::to_string(color.r * 65536 + color.g * 256 + color.b) + "/" + visible;
    auto& img = text_cache_[key];
    if (!img.texture) {
        auto opaque = color; opaque.a = 255;
        if (auto* surface = TTF_RenderUTF8_Blended(font, visible.c_str(), opaque)) {
            img = {SDL_CreateTextureFromSurface(ren_, surface), surface->w, surface->h};
            if (img.texture) SDL_SetTextureScaleMode(img.texture,SDL_ScaleModeLinear);
            SDL_FreeSurface(surface);
        }
    }
    if (!img.texture) return;
    SDL_SetTextureAlphaMod(img.texture, color.a);
    const SDL_Rect dst{x - (center ? img.w/2 : 0),y,img.w,img.h};
    SDL_RenderCopy(ren_, img.texture, nullptr, &dst);
}

int HostUI::paragraph(const std::string& value, int x, int y, int width, bool center, bool heading) {
    auto* font=body_;
    auto* measured=localized_font(font,language_);
    const int line_height=std::max(TTF_FontLineSkip(measured),23);
    std::string line, word;
    const auto flush=[&] {
        if (line.empty()) return;
        text(font,line,x,y,heading?t_.text:t_.muted,width,center);
        y+=line_height;
        line.clear();
    };
    int actual=0;
    TTF_SizeUTF8(measured,value.c_str(),&actual,nullptr);
    if (actual<=width) {
        line=value;
        flush();
        return y;
    }
    const auto append=[&](std::string_view token, bool add_space) {
        auto next=line;
        if (add_space && !next.empty()) next+=' ';
        next+=token;
        int pixels=0;
        TTF_SizeUTF8(measured,next.c_str(),&pixels,nullptr);
        if (!line.empty() && pixels>width) {
            flush();
            line=token;
        } else line=std::move(next);
    };
    bool space=false;
    for (size_t i=0;i<value.size();) {
        const auto byte=uint8_t(value[i]);
        size_t end=i+1;
        while (end<value.size() && (uint8_t(value[end])&0xc0)==0x80) ++end;
        // CJK script can wrap between characters without intervening spaces.
        const bool ideograph=end-i==3 && byte>=0xe3 && byte<=0xef && ui_languages[language_].font_face>=0;
        if (ideograph || std::isspace(byte)) {
            if (!word.empty()) {append(word,space);word.clear();space=false;}
            if (ideograph) {append(std::string_view(value).substr(i,end-i),space);space=false;}
            else space=true;
        } else word.append(value,i,end-i);
        i=end;
    }
    if (!word.empty()) append(word,space);
    flush();
    return y;
}

HostUI::Texture HostUI::upload_image(const uint8_t* rgba, int w, int h, int stride) {
    Texture texture(SDL_CreateTexture(ren_,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STATIC,w,h));
    if (!texture || SDL_UpdateTexture(texture.get(),nullptr,rgba,stride)!=0) return {};
    SDL_SetTextureBlendMode(texture.get(),SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(texture.get(),SDL_ScaleModeLinear);
    return texture;
}

HostUI::Bitmap* HostUI::load_image(const std::string& path) {
    if (path.empty()) return nullptr;
    if (auto it=images_.find(path);it!=images_.end()) {
        it->second.last_used=SDL_GetTicks64();
        return it->second.rgba.empty()?nullptr:&it->second;
    }

    Bitmap image;
    image.last_used=SDL_GetTicks64();
    png_image png{};
    png.version=PNG_IMAGE_VERSION;
#ifdef _WIN32
    std::unique_ptr<FILE,decltype(&std::fclose)> file(
        _wfopen(std::filesystem::u8path(path).c_str(),L"rb"),std::fclose);
    const bool opened=file && png_image_begin_read_from_stdio(&png,file.get());
#else
    const bool opened=png_image_begin_read_from_file(&png,path.c_str());
#endif
    if (opened && png.width>0 && png.height>0 &&
        png.width<=4096 && png.height<=4096) {
        png.format=PNG_FORMAT_RGBA;
        std::vector<uint8_t> rgba(PNG_IMAGE_SIZE(png));
        if (png_image_finish_read(&png,nullptr,rgba.data(),0,nullptr)) {
            image.rgba=std::move(rgba);
            image.w=int(png.width);
            image.h=int(png.height);
            if (path.starts_with(assets_+"/icons/")) {
                for (size_t i=0;i<image.rgba.size();i+=4)
                    image.rgba[i]=image.rgba[i+1]=image.rgba[i+2]=255;
            }
        }
    }
    png_image_free(&png);

    constexpr size_t max_image_bytes=96*1024*1024;
    while (images_.size()>=64 || image_bytes_+image.rgba.size()>max_image_bytes) {
        const auto oldest=std::min_element(images_.begin(),images_.end(),[](const auto& a,const auto& b){
            return a.second.last_used<b.second.last_used;
        });
        image_bytes_-=oldest->second.rgba.size();
        images_.erase(oldest);
    }
    image_bytes_+=image.rgba.size();
    auto& loaded=images_.emplace(path,std::move(image)).first->second;
    return loaded.rgba.empty()?nullptr:&loaded;
}

SDL_Texture* HostUI::filtered_image(Bitmap& image, SDL_Rect source, int w, int h) {
    // Shrink in each dimension before uploading. SDL handles enlargement with linear filtering.
    w=std::min(w,source.w);
    h=std::min(h,source.h);
    const auto found=std::find_if(image.filtered.begin(),image.filtered.end(),[&](const auto& entry){
        return entry.w==w && entry.h==h && SDL_RectEquals(&entry.source,&source);
    });
    if (found!=image.filtered.end()) {
        auto* texture=found->texture.get();
        std::rotate(image.filtered.begin(),found,found+1);
        return texture;
    }

    const auto* pixels=image.rgba.data()+(size_t(source.y)*image.w+source.x)*4;
    Texture texture;
    if (w==source.w && h==source.h) {
        texture=upload_image(pixels,w,h,image.w*4);
    } else {
        // Average the exact source footprint of each destination pixel. Weighting colors by
        // alpha keeps transparent PNG pixels from producing dark or colored fringes.
        std::vector<uint8_t> scaled(size_t(w)*h*4);
        const int area=source.w*source.h;
        for (int y=0;y<h;++y) {
            const int top=y*source.h, bottom=top+source.h;
            for (int x=0;x<w;++x) {
                const int left=x*source.w, right=left+source.w;
                uint64_t alpha=0, rgb[3]{};
                for (int sy=top/h;sy<=(bottom-1)/h;++sy) {
                    const int vertical=std::min(bottom,(sy+1)*h)-std::max(top,sy*h);
                    const auto* row=pixels+size_t(sy)*image.w*4;
                    for (int sx=left/w;sx<=(right-1)/w;++sx) {
                        const int horizontal=std::min(right,(sx+1)*w)-std::max(left,sx*w);
                        const auto* rgba=row+sx*4;
                        const uint64_t weight=uint64_t(vertical)*horizontal*rgba[3];
                        alpha+=weight;
                        for (int channel=0;channel<3;++channel) rgb[channel]+=weight*rgba[channel];
                    }
                }
                auto* out=scaled.data()+(size_t(y)*w+x)*4;
                out[3]=uint8_t((alpha+area/2)/area);
                if (alpha) {
                    for (int channel=0;channel<3;++channel)
                        out[channel]=uint8_t((rgb[channel]+alpha/2)/alpha);
                }
            }
        }
        texture=upload_image(scaled.data(),w,h,w*4);
    }
    if (!texture) return nullptr;

    constexpr size_t variants=6;
    if (image.filtered.size()==variants) image.filtered.pop_back();
    image.filtered.insert(image.filtered.begin(),{source,w,h,std::move(texture)});
    return image.filtered.front().texture.get();
}

bool HostUI::picture(const std::string& path, SDL_Rect box, bool cover, bool tint) {
    if (box.w<1 || box.h<1) return false;
    auto* image=load_image(path);
    if (!image) return false;
    SDL_Rect src{0,0,image->w,image->h};
    if (cover) {
        if (int64_t(image->w)*box.h>int64_t(image->h)*box.w) {
            src.w=std::max(1,image->h*box.w/box.h);
            src.x=(image->w-src.w)/2;
        } else {
            src.h=std::max(1,image->w*box.h/box.w);
            src.y=(image->h-src.h)/2;
        }
    } else {
        const float scale=std::min(float(box.w)/image->w,float(box.h)/image->h);
        const int w=std::max(1,int(image->w*scale)), h=std::max(1,int(image->h*scale));
        box={box.x+(box.w-w)/2,box.y+(box.h-h)/2,w,h};
    }
    if (auto* texture=filtered_image(*image,src,box.w,box.h)) {
        SDL_SetTextureColorMod(texture,tint?t_.text.r:255,tint?t_.text.g:255,tint?t_.text.b:255);
        return SDL_RenderCopy(ren_,texture,nullptr,&box)==0;
    }
    return false;
}

void HostUI::action(SDL_Rect rect, std::function<void()> invoke) {
    targets_.push_back({rect,std::move(invoke)});
    if (focus_ == int(targets_.size())-1)
        round({rect.x+6, rect.y+rect.h-3, std::max(1, rect.w-12), 2}, 1, orange);
}

SDL_Rect HostUI::button_surface(SDL_Rect rect, std::string_view id, bool primary, bool flat) {
    auto key=std::to_string(rect.x)+"/"+std::to_string(rect.y)+"/"+std::string(id);
    auto& motion=button_motion_[key];
    const auto now=SDL_GetTicks64();
    const float step=motion.updated?1.f-std::exp(-float(now-motion.updated)/48.f):0.f;
    motion.updated=now;
    const bool hover=inside(rect,mx_,my_);
    const bool pressed=pressed_ && SDL_RectEquals(&rect,&*pressed_) &&
        ((mouse_down_ && hover) || (!mouse_down_ && now-release_time_<60));
    motion.hover+=step*(float(hover)-motion.hover);
    motion.press+=step*(float(pressed)-motion.press);
    const auto mix=[](Uint8 a, Uint8 b, float fraction) {return Uint8(std::lerp(float(a),float(b),fraction));};
    const auto base=primary?t_.text:flat?t_.panel:t_.raised;
    const auto over=primary?t_.muted:t_.hover;
    const float amount=std::min(1.f,motion.hover*.7f+motion.press*.3f);
    const SDL_Color color{mix(base.r,over.r,amount),mix(base.g,over.g,amount),mix(base.b,over.b,amount),255};
    const int inset=int(std::lround(motion.press*2));
    SDL_Rect face{rect.x+inset,rect.y+inset,rect.w-2*inset,rect.h-2*inset};
    round(face,11,color);
    return face;
}

void HostUI::button(SDL_Rect rect, std::string value, std::function<void()> callback, bool primary) {
    const auto face=button_surface(rect,value,primary);
    auto* font=localized_font(body_,language_);
    text(body_,value,face.x+face.w/2,face.y+(face.h-TTF_FontHeight(font))/2,
         primary?t_.ink:t_.text,face.w-16,true);
    action(rect,std::move(callback));
}

void HostUI::toggle_switch(SDL_Rect rect, bool on, std::function<void()> callback) {
    const auto face=button_surface(rect,"toggle");
    SDL_Rect track{face.x+(face.w-38)/2,face.y+(face.h-21)/2,38,21};
    round(track,11,on?SDL_Color{38,140,92,255}:t_.muted);
    round({track.x+(on?20:3),track.y+3,15,15},8,{255,255,255,255});
    action(rect,std::move(callback));
}

void HostUI::popup(SDL_Rect anchor, SDL_Rect bounds, const std::vector<Choice>& choices, int columns) {
    constexpr int inset=6, item_h=35, cell_h=39;
    const int rows=(int(choices.size())+columns-1)/columns;
    const int cell_w=columns==1?std::max(164,anchor.w):std::max(156,(anchor.w-2*inset)/columns);
    const int w=columns*cell_w+2*inset, h=rows*cell_h+2*inset;
    const int below=anchor.y+anchor.h+6, above=anchor.y-h-6;
    const SDL_Rect menu{std::clamp(anchor.x,bounds.x,std::max(bounds.x,bounds.x+bounds.w-w)),
                        std::clamp(below+h<=bounds.y+bounds.h?below:above,
                                   bounds.y,std::max(bounds.y,bounds.y+bounds.h-h)),w,h};
    popup_area_=menu;
    targets_.clear();
    card(menu,t_.panel,14,true);
    for (size_t i=0;i<choices.size();++i) {
        const auto& choice=choices[i];
        const SDL_Rect item{menu.x+inset+int(i%columns)*cell_w,
                            menu.y+inset+int(i/columns)*cell_h,cell_w-2,item_h};
        if (choice.language) {
            const auto face=button_surface(item,choice.title,choice.selected);
            const size_t language=ui_language_index(choice.language->code);
            auto* font=localized_font(body_,language);
            picture(assets_+"/flags/"+choice.language->flag+"_512x512.png",{face.x+8,face.y+7,21,21});
            text(body_,choice.title,face.x+37,face.y+(face.h-TTF_FontHeight(font))/2,
                 choice.selected?t_.ink:t_.text,face.w-44,false,language);
            action(item,[this,select=choice.select]{open_choice_=focus_=-1;select();});
        } else button(item,choice.title,[this,select=choice.select]{open_choice_=focus_=-1;select();},choice.selected);
    }
}

void HostUI::field(SDL_Rect rect, const std::string& name, const std::string& value, int index) {
    text(small_, name, rect.x, rect.y-19,t_.muted,rect.w);
    card(rect,field_ == index ? t_.hover : t_.raised,9);
    const auto tail = field_ == index && (SDL_GetTicks64()/550)%2 == 0 ? "|" : "";
    text(body_,value+tail,rect.x+12,rect.y+10,t_.text,rect.w-22);
    action(rect,[this,index]{field_=index;});
}

}
