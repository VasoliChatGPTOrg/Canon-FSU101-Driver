#pragma once
#include "device.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace fsu101::sane {
enum Option {
    count,mode,resolution,preview,left,top,right,bottom,brightness,contrast,gamma_percent,threshold,
    trim,background,border,deskew,punch,descreen,sharpen,ambient,wait_button,ink,option_count
};
constexpr SANE_Word resolutions[]={6,150,200,300,400,600,1200};
constexpr const char* modes[]={"Gray","Color","Lineart","Error diffusion","Adaptive text",nullptr};
constexpr const char* inks[]={"None","Drop red","Drop green","Drop blue","Enhance red","Enhance green","Enhance blue",nullptr};
constexpr unsigned flags[]={FSU101_AUTO_CROP,FSU101_BACKGROUND,FSU101_BORDER,FSU101_DESKEW,
                            FSU101_PUNCH,FSU101_DESCREEN,FSU101_SHARPEN,FSU101_AMBIENT,FSU101_BUTTON_START};
constexpr SANE_Fixed mm(unsigned units) {return SANE_FIX(units*25.4/1200);}
inline unsigned units(SANE_Fixed v) {return unsigned(std::lround(SANE_UNFIX(v)*1200/25.4));}
constexpr SANE_Range horizontal{0,mm(FSU101_BED_WIDTH),0},vertical{0,mm(FSU101_BED_HEIGHT),0};
constexpr SANE_Range tone{-100,100,1},gamma_range{50,300,1},byte_range{0,255,1};

struct Options {
    SANE_Option_Descriptor descriptor[option_count]{};
    SANE_Word value[option_count]{};
    Options() {
        auto add=[&](Option id,const char* name,const char* title,SANE_Value_Type type=SANE_TYPE_BOOL,
                     SANE_Unit unit=SANE_UNIT_NONE,const SANE_Range* range=nullptr,int initial=0) {
            auto& d=descriptor[id];
            d.name=name; d.title=d.desc=title; d.type=type; d.unit=unit;
            d.cap=SANE_CAP_SOFT_DETECT|(id==count ? 0 : SANE_CAP_SOFT_SELECT);
            d.size=type==SANE_TYPE_STRING ? 32 : sizeof(SANE_Word);
            if (range) {d.constraint_type=SANE_CONSTRAINT_RANGE; d.constraint.range=range;}
            value[id]=initial;
        };
        add(count,"","Number of options",SANE_TYPE_INT,SANE_UNIT_NONE,nullptr,option_count);
        add(mode,"mode","Scan mode",SANE_TYPE_STRING);
        descriptor[mode].constraint_type=SANE_CONSTRAINT_STRING_LIST;
        descriptor[mode].constraint.string_list=modes;
        add(resolution,"resolution","Scan resolution",SANE_TYPE_INT,SANE_UNIT_DPI,nullptr,300);
        descriptor[resolution].constraint_type=SANE_CONSTRAINT_WORD_LIST;
        descriptor[resolution].constraint.word_list=resolutions;
        add(preview,"preview","Preview at 150 dpi");
        add(left,"tl-x","Left edge",SANE_TYPE_FIXED,SANE_UNIT_MM,&horizontal);
        add(top,"tl-y","Top edge",SANE_TYPE_FIXED,SANE_UNIT_MM,&vertical);
        add(right,"br-x","Right edge",SANE_TYPE_FIXED,SANE_UNIT_MM,&horizontal,horizontal.max);
        add(bottom,"br-y","Bottom edge",SANE_TYPE_FIXED,SANE_UNIT_MM,&vertical,vertical.max);
        add(brightness,"brightness","Brightness",SANE_TYPE_INT,SANE_UNIT_PERCENT,&tone);
        add(contrast,"contrast","Contrast",SANE_TYPE_INT,SANE_UNIT_PERCENT,&tone);
        add(gamma_percent,"gamma-percent","Gamma (100 = linear)",SANE_TYPE_INT,SANE_UNIT_PERCENT,&gamma_range,110);
        add(threshold,"threshold","Black and white threshold",SANE_TYPE_INT,SANE_UNIT_NONE,&byte_range,128);
        add(trim,"auto-crop","Trim outer borders");
        add(background,"remove-background","Suppress background and bleed-through");
        add(border,"remove-border","Remove borders");
        add(deskew,"deskew","Straighten page");
        add(punch,"remove-punch","Remove punch holes");
        add(descreen,"descreen","Reduce screen patterns");
        add(sharpen,"sharpen","Sharpen edges");
        add(ambient,"ambient","Open cover with ambient reference (A4 maximum)");
        add(wait_button,"wait-for-button","Wait for physical START for up to two minutes");
        add(ink,"ink","Color dropout or enhancement",SANE_TYPE_STRING);
        descriptor[ink].constraint_type=SANE_CONSTRAINT_STRING_LIST;
        descriptor[ink].constraint.string_list=inks;
    }
    SANE_Status control(int id,SANE_Action action,void* data,SANE_Int* info) {
        if (info) *info=0;
        if (!data || id<0 || id>=option_count) return SANE_STATUS_INVAL;
        const auto& d=descriptor[id];
        const auto list=d.type==SANE_TYPE_STRING ? d.constraint.string_list : nullptr;
        if (action==SANE_ACTION_GET_VALUE) {
            if (list) std::strcpy(static_cast<char*>(data),list[value[id]]);
            else std::memcpy(data,&value[id],sizeof(SANE_Word));
            return SANE_STATUS_GOOD;
        }
        if (action!=SANE_ACTION_SET_VALUE || !id) return SANE_STATUS_INVAL;
        SANE_Word v=0;
        if (list) {
            while (list[v] && std::strncmp(list[v],static_cast<char*>(data),d.size)) ++v;
            if (!list[v]) return SANE_STATUS_INVAL;
        } else {
            std::memcpy(&v,data,sizeof v);
            if (d.type==SANE_TYPE_BOOL && v!=0 && v!=1) return SANE_STATUS_INVAL;
            if (id==resolution && std::find(resolutions+1,resolutions+7,v)==resolutions+7) return SANE_STATUS_INVAL;
            if (d.constraint_type==SANE_CONSTRAINT_RANGE) {
                const auto& range=*d.constraint.range;
                const int adjusted=std::clamp(v,range.min,range.max);
                if (adjusted!=v) {
                    if (info) *info|=SANE_INFO_INEXACT;
                    v=adjusted;
                    std::memcpy(data,&v,sizeof v);
                }
            }
        }
        value[id]=v;
        if (info) *info|=SANE_INFO_RELOAD_PARAMS;
        if (v && (id==sharpen || id==descreen)) {
            value[id==sharpen ? descreen : sharpen]=0;
            if (info) *info|=SANE_INFO_RELOAD_OPTIONS;
        }
        if (id==ambient && v) {
            value[right]=std::min(value[right],mm(FSU101_A4_WIDTH));
            value[bottom]=std::min(value[bottom],mm(FSU101_A4_HEIGHT));
            if (info) *info|=SANE_INFO_RELOAD_OPTIONS;
        }
        return SANE_STATUS_GOOD;
    }
    FsuRequest request() const {
        auto r=fsu_request(value[resolution]);
        r.mode=value[mode];
        r.x=units(value[left]); r.y=units(value[top]);
        r.width=units(value[right])-r.x; r.height=units(value[bottom])-r.y;
        r.brightness=value[brightness]; r.contrast=value[contrast];
        r.gamma=value[gamma_percent]; r.threshold=value[threshold];
        if (value[preview]) r.flags|=FSU101_PREVIEW;
        for (int i=trim;i<=wait_button;++i) if (value[i]) r.flags|=flags[i-trim];
        r.flags|=unsigned(value[ink])<<FSU101_INK_SHIFT;
        return r;
    }
};
}
