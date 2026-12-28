#include "game_input.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct { const char *name; uint16_t code; } key_names[]={
    {"a",FGO_KEY_A},{"b",FGO_KEY_B},{"c",FGO_KEY_C},{"d",FGO_KEY_D},{"e",FGO_KEY_E},{"f",FGO_KEY_F},{"g",FGO_KEY_G},
    {"h",FGO_KEY_H},{"i",FGO_KEY_I},{"j",FGO_KEY_J},{"k",FGO_KEY_K},{"l",FGO_KEY_L},{"m",FGO_KEY_M},{"n",FGO_KEY_N},
    {"o",FGO_KEY_O},{"p",FGO_KEY_P},{"q",FGO_KEY_Q},{"r",FGO_KEY_R},{"s",FGO_KEY_S},{"t",FGO_KEY_T},{"u",FGO_KEY_U},
    {"v",FGO_KEY_V},{"w",FGO_KEY_W},{"x",FGO_KEY_X},{"y",FGO_KEY_Y},{"z",FGO_KEY_Z},
    {"1",FGO_KEY_1},{"2",FGO_KEY_2},{"3",FGO_KEY_3},{"4",FGO_KEY_4},{"5",FGO_KEY_5},{"6",FGO_KEY_6},{"7",FGO_KEY_7},
    {"8",FGO_KEY_8},{"9",FGO_KEY_9},{"0",FGO_KEY_0},
    {"enter",FGO_KEY_ENTER},{"escape",FGO_KEY_ESCAPE},{"backspace",FGO_KEY_BACKSPACE},{"tab",FGO_KEY_TAB},
    {"space",FGO_KEY_SPACE},{"minus",FGO_KEY_MINUS},{"equals",FGO_KEY_EQUALS},{"left_bracket",FGO_KEY_LEFT_BRACKET},
    {"right_bracket",FGO_KEY_RIGHT_BRACKET},{"backslash",FGO_KEY_BACKSLASH},{"semicolon",FGO_KEY_SEMICOLON},
    {"apostrophe",FGO_KEY_APOSTROPHE},{"grave",FGO_KEY_GRAVE},{"comma",FGO_KEY_COMMA},{"period",FGO_KEY_PERIOD},
    {"slash",FGO_KEY_SLASH},{"caps_lock",FGO_KEY_CAPS_LOCK},
    {"f1",FGO_KEY_F1},{"f2",FGO_KEY_F2},{"f3",FGO_KEY_F3},{"f4",FGO_KEY_F4},{"f5",FGO_KEY_F5},{"f6",FGO_KEY_F6},
    {"f7",FGO_KEY_F7},{"f8",FGO_KEY_F8},{"f9",FGO_KEY_F9},{"f10",FGO_KEY_F10},{"f11",FGO_KEY_F11},{"f12",FGO_KEY_F12},
    {"insert",FGO_KEY_INSERT},{"home",FGO_KEY_HOME},{"page_up",FGO_KEY_PAGE_UP},{"delete",FGO_KEY_DELETE},
    {"end",FGO_KEY_END},{"page_down",FGO_KEY_PAGE_DOWN},
    {"right",FGO_KEY_RIGHT},{"left",FGO_KEY_LEFT},{"down",FGO_KEY_DOWN},{"up",FGO_KEY_UP},
    {"kp_divide",FGO_KEY_KP_DIVIDE},{"kp_multiply",FGO_KEY_KP_MULTIPLY},{"kp_minus",FGO_KEY_KP_MINUS},
    {"kp_plus",FGO_KEY_KP_PLUS},{"kp_enter",FGO_KEY_KP_ENTER},{"kp_1",FGO_KEY_KP_1},{"kp_2",FGO_KEY_KP_2},
    {"kp_3",FGO_KEY_KP_3},{"kp_4",FGO_KEY_KP_4},{"kp_5",FGO_KEY_KP_5},{"kp_6",FGO_KEY_KP_6},{"kp_7",FGO_KEY_KP_7},
    {"kp_8",FGO_KEY_KP_8},{"kp_9",FGO_KEY_KP_9},{"kp_0",FGO_KEY_KP_0},{"kp_period",FGO_KEY_KP_PERIOD},
    {"left_ctrl",FGO_KEY_LEFT_CTRL},{"left_shift",FGO_KEY_LEFT_SHIFT},{"left_alt",FGO_KEY_LEFT_ALT},
    {"right_ctrl",FGO_KEY_RIGHT_CTRL},{"right_shift",FGO_KEY_RIGHT_SHIFT},{"right_alt",FGO_KEY_RIGHT_ALT},
    {"mouse_right",FGO_KEY_MOUSE_RIGHT},{"mouse_middle",FGO_KEY_MOUSE_MIDDLE},{"mouse_x1",FGO_KEY_MOUSE_X1},
    {"mouse_x2",FGO_KEY_MOUSE_X2}};
static const struct { const char *name; uint32_t button; } pad_names[]={
    {"a",FGO_PAD_A},{"b",FGO_PAD_B},{"x",FGO_PAD_X},{"y",FGO_PAD_Y},{"back",FGO_PAD_BACK},{"guide",FGO_PAD_GUIDE},
    {"start",FGO_PAD_START},{"left_stick",FGO_PAD_LEFT_STICK},{"right_stick",FGO_PAD_RIGHT_STICK},
    {"left_shoulder",FGO_PAD_LEFT_SHOULDER},{"right_shoulder",FGO_PAD_RIGHT_SHOULDER},{"dpad_up",FGO_PAD_DPAD_UP},
    {"dpad_down",FGO_PAD_DPAD_DOWN},{"dpad_left",FGO_PAD_DPAD_LEFT},{"dpad_right",FGO_PAD_DPAD_RIGHT},
    {"left_trigger",FGO_PAD_LEFT_TRIGGER},{"right_trigger",FGO_PAD_RIGHT_TRIGGER},
    /* The same buttons by position and by what a PlayStation pad prints on them. */
    {"south",FGO_PAD_A},{"east",FGO_PAD_B},{"west",FGO_PAD_X},{"north",FGO_PAD_Y},
    {"cross",FGO_PAD_A},{"circle",FGO_PAD_B},{"square",FGO_PAD_X},{"triangle",FGO_PAD_Y},
    {"l1",FGO_PAD_LEFT_SHOULDER},{"r1",FGO_PAD_RIGHT_SHOULDER},{"l2",FGO_PAD_LEFT_TRIGGER},{"r2",FGO_PAD_RIGHT_TRIGGER},
    {"l3",FGO_PAD_LEFT_STICK},{"r3",FGO_PAD_RIGHT_STICK}};
static const char *const action_names[FGO_ACTION_COUNT]={"attack","dash","target","noble_phantasm","camera"};
static const char *const move_names[FGO_MOVE_COUNT]={"move.up","move.down","move.left","move.right"};

const char *fgo_game_key_name(uint32_t code) {
    for(size_t i=0;i<sizeof key_names/sizeof *key_names;++i)if(key_names[i].code==code)return key_names[i].name;
    return NULL;
}
uint32_t fgo_game_key_code(const char *name,size_t length) {
    if(!name)return 0;
    for(size_t i=0;i<sizeof key_names/sizeof *key_names;++i)
        if(strlen(key_names[i].name)==length && !memcmp(key_names[i].name,name,length))return key_names[i].code;
    return 0;
}

void fgo_game_bindings_default(fgo_game_bindings *b) {
    if(!b)return;
    memset(b,0,sizeof *b);
    b->move_keys[FGO_MOVE_UP][0]=FGO_KEY_W;b->move_keys[FGO_MOVE_UP][1]=FGO_KEY_UP;
    b->move_keys[FGO_MOVE_DOWN][0]=FGO_KEY_S;b->move_keys[FGO_MOVE_DOWN][1]=FGO_KEY_DOWN;
    b->move_keys[FGO_MOVE_LEFT][0]=FGO_KEY_A;b->move_keys[FGO_MOVE_LEFT][1]=FGO_KEY_LEFT;
    b->move_keys[FGO_MOVE_RIGHT][0]=FGO_KEY_D;b->move_keys[FGO_MOVE_RIGHT][1]=FGO_KEY_RIGHT;
    b->action_keys[FGO_ACTION_ATTACK][0]=FGO_KEY_MOUSE_RIGHT;b->action_keys[FGO_ACTION_ATTACK][1]=FGO_KEY_E;
    b->action_keys[FGO_ACTION_DASH][0]=FGO_KEY_LEFT_SHIFT;
    b->action_keys[FGO_ACTION_TARGET][0]=FGO_KEY_Q;b->action_keys[FGO_ACTION_TARGET][1]=FGO_KEY_F;
    b->action_keys[FGO_ACTION_NOBLE_PHANTASM][0]=FGO_KEY_SPACE;
    b->action_keys[FGO_ACTION_CAMERA][0]=FGO_KEY_C;b->action_keys[FGO_ACTION_CAMERA][1]=FGO_KEY_MOUSE_MIDDLE;
    b->action_pad[FGO_ACTION_ATTACK]=FGO_PAD_X|FGO_PAD_RIGHT_TRIGGER;
    b->action_pad[FGO_ACTION_DASH]=FGO_PAD_A|FGO_PAD_RIGHT_SHOULDER;
    b->action_pad[FGO_ACTION_TARGET]=FGO_PAD_B|FGO_PAD_LEFT_SHOULDER;
    b->action_pad[FGO_ACTION_NOBLE_PHANTASM]=FGO_PAD_Y;
    b->action_pad[FGO_ACTION_CAMERA]=FGO_PAD_RIGHT_STICK;
    b->pad_enabled=1;b->keyboard_enabled=1;b->pad_move_stick=0;b->pad_dpad_moves=1;b->pad_background=0;
    b->pad_deadzone=0.24f;b->pad_outer=0.95f;b->trigger_threshold=0.25f;
}
static int bindings_valid(const fgo_game_bindings *b) {
    if(!b || b->pad_enabled>1 || b->keyboard_enabled>1 || b->pad_move_stick>1 || b->pad_dpad_moves>1 || b->pad_background>1)return 0;
    if(!(b->pad_deadzone>=0.0f && b->pad_deadzone<=0.9f))return 0;
    if(!(b->pad_outer>=b->pad_deadzone+0.05f && b->pad_outer<=1.0f))return 0;
    if(!(b->trigger_threshold>=0.05f && b->trigger_threshold<=0.95f))return 0;
    for(unsigned i=0;i<FGO_MOVE_COUNT;++i)for(unsigned k=0;k<FGO_GAME_BINDING_KEYS;++k)if(b->move_keys[i][k]>=FGO_KEY_LIMIT)return 0;
    for(unsigned i=0;i<FGO_ACTION_COUNT;++i){
        for(unsigned k=0;k<FGO_GAME_BINDING_KEYS;++k)if(b->action_keys[i][k]>=FGO_KEY_LIMIT)return 0;
        if(b->action_pad[i]&~(uint32_t)FGO_PAD_BUTTON_MASK)return 0;
    }
    return 1;
}

/* ---- configuration text ---- */
static int is_space(char c) { return c==' ' || c=='\t' || c=='\r'; }
static int fail(char *error,size_t bytes,unsigned line,const char *reason) {
    if(error && bytes)snprintf(error,bytes,"line %u: %s",line,reason);
    return 0;
}
/* Splits "a, b c" into tokens; returns the count or -1 when more than max. */
static int tokens(const char *value,size_t length,const char *out[],size_t out_length[],int max) {
    int count=0;size_t i=0;
    while(i<length){
        while(i<length && (is_space(value[i]) || value[i]==','))++i;
        if(i>=length)break;
        size_t start=i;
        while(i<length && !is_space(value[i]) && value[i]!=',')++i;
        if(count==max)return -1;
        out[count]=value+start;out_length[count]=i-start;++count;
    }
    return count;
}
static int token_is(const char *token,size_t length,const char *word) {
    return strlen(word)==length && !memcmp(token,word,length);
}
static int parse_keys(const char *value,size_t length,uint16_t out[FGO_GAME_BINDING_KEYS]) {
    const char *token[FGO_GAME_BINDING_KEYS];size_t token_length[FGO_GAME_BINDING_KEYS];
    int count=tokens(value,length,token,token_length,FGO_GAME_BINDING_KEYS);
    if(count<=0)return 0;
    uint16_t keys[FGO_GAME_BINDING_KEYS]={0};
    if(count==1 && token_is(token[0],token_length[0],"none")){memcpy(out,keys,sizeof keys);return 1;}
    for(int i=0;i<count;++i){
        uint32_t code=fgo_game_key_code(token[i],token_length[i]);
        if(!code)return 0;
        keys[i]=(uint16_t)code;
    }
    memcpy(out,keys,sizeof keys);return 1;
}
static int parse_pad(const char *value,size_t length,uint32_t *out) {
    const char *token[8];size_t token_length[8];
    int count=tokens(value,length,token,token_length,8);
    if(count<=0)return 0;
    if(count==1 && token_is(token[0],token_length[0],"none")){*out=0;return 1;}
    uint32_t mask=0;
    for(int i=0;i<count;++i){
        uint32_t button=0;
        for(size_t n=0;n<sizeof pad_names/sizeof *pad_names;++n)
            if(token_is(token[i],token_length[i],pad_names[n].name))button=pad_names[n].button;
        if(!button)return 0;
        mask|=button;
    }
    *out=mask;return 1;
}
static int parse_flag(const char *value,size_t length,uint32_t *out) {
    if(length!=1 || (value[0]!='0' && value[0]!='1'))return 0;
    *out=(uint32_t)(value[0]-'0');return 1;
}
static int parse_fraction(const char *value,size_t length,float *out) {
    char text[32];
    if(!length || length>=sizeof text)return 0;
    for(size_t i=0;i<length;++i)if(!((value[i]>='0' && value[i]<='9') || value[i]=='.'))return 0;
    memcpy(text,value,length);text[length]=0;
    char *end=NULL;double parsed=strtod(text,&end);
    if(!end || *end || !(parsed>=0.0 && parsed<=1.0))return 0;
    *out=(float)parsed;return 1;
}
fgo_status fgo_game_bindings_parse(fgo_game_bindings *bindings,const char *text,size_t bytes,char *error,size_t error_bytes) {
    if(error && error_bytes)error[0]=0;
    if(!bindings || (!text && bytes) || !bindings_valid(bindings))return FGO_INVALID;
    fgo_game_bindings next=*bindings;
    unsigned line=0;size_t at=0;
    while(at<bytes){
        size_t end=at;while(end<bytes && text[end]!='\n')++end;
        ++line;
        size_t first=at,last=end;
        for(size_t i=at;i<end;++i)if(text[i]=='#'){last=i;break;}
        at=end<bytes?end+1:end;
        while(first<last && is_space(text[first]))++first;
        while(last>first && is_space(text[last-1]))--last;
        if(first==last)continue;
        size_t equals=first;while(equals<last && text[equals]!='=')++equals;
        if(equals==last){fail(error,error_bytes,line,"expected name = value");return FGO_INVALID;}
        size_t name_end=equals;while(name_end>first && is_space(text[name_end-1]))--name_end;
        size_t value_at=equals+1;while(value_at<last && is_space(text[value_at]))++value_at;
        const char *name=text+first,*value=text+value_at;
        const size_t name_length=name_end-first,value_length=last-value_at;
        int known=0,ok=0;
        for(unsigned i=0;i<FGO_MOVE_COUNT && !known;++i)
            if(token_is(name,name_length,move_names[i])){known=1;ok=parse_keys(value,value_length,next.move_keys[i]);}
        for(unsigned i=0;i<FGO_ACTION_COUNT && !known;++i){
            if(token_is(name,name_length,action_names[i])){known=1;ok=parse_keys(value,value_length,next.action_keys[i]);}
            else if(name_length>4 && !memcmp(name,"pad.",4) && token_is(name+4,name_length-4,action_names[i])){
                known=1;ok=parse_pad(value,value_length,&next.action_pad[i]);}
        }
        if(!known){
            known=1;
            if(token_is(name,name_length,"pad.move")){
                if(token_is(value,value_length,"left_stick")){next.pad_move_stick=0;ok=1;}
                else if(token_is(value,value_length,"right_stick")){next.pad_move_stick=1;ok=1;}
            }
            else if(token_is(name,name_length,"pad.dpad_moves"))ok=parse_flag(value,value_length,&next.pad_dpad_moves);
            else if(token_is(name,name_length,"pad.enabled"))ok=parse_flag(value,value_length,&next.pad_enabled);
            else if(token_is(name,name_length,"pad.background"))ok=parse_flag(value,value_length,&next.pad_background);
            else if(token_is(name,name_length,"keyboard.enabled"))ok=parse_flag(value,value_length,&next.keyboard_enabled);
            else if(token_is(name,name_length,"pad.deadzone"))ok=parse_fraction(value,value_length,&next.pad_deadzone);
            else if(token_is(name,name_length,"pad.outer"))ok=parse_fraction(value,value_length,&next.pad_outer);
            else if(token_is(name,name_length,"pad.trigger_threshold"))ok=parse_fraction(value,value_length,&next.trigger_threshold);
            else known=0;
        }
        if(!known){fail(error,error_bytes,line,"unknown setting");return FGO_INVALID;}
        if(!ok){fail(error,error_bytes,line,"invalid value");return FGO_INVALID;}
    }
    if(!bindings_valid(&next)){fail(error,error_bytes,line,"settings out of range (deadzone 0..0.9, outer deadzone+0.05..1, trigger 0.05..0.95)");return FGO_INVALID;}
    *bindings=next;return FGO_OK;
}

/* ---- state ---- */
static int bit_get(const uint8_t *bits,uint32_t code) { return code && code<FGO_KEY_LIMIT && ((bits[code>>3]>>(code&7))&1); }
static void bit_set(uint8_t *bits,uint32_t code,int value) {
    if(value)bits[code>>3]|=(uint8_t)(1u<<(code&7));else bits[code>>3]&=(uint8_t)~(1u<<(code&7));
}
fgo_status fgo_game_input_init(fgo_game_input *s,const fgo_game_bindings *bindings) {
    if(!s)return FGO_INVALID;
    fgo_game_bindings chosen;
    if(bindings)chosen=*bindings;else fgo_game_bindings_default(&chosen);
    if(!bindings_valid(&chosen))return FGO_INVALID;
    memset(s,0,sizeof *s);
    s->bindings=chosen;s->initialized=1;
    return FGO_OK;
}
void fgo_game_input_host_sink(void *user,const fgo_host_input_event *event) {
    fgo_game_input *s=user;
    if(!s || s->initialized!=1 || !event)return;
    switch(event->kind){
    case FGO_HOST_KEY_DOWN:
        if(!event->code || event->code>=FGO_KEY_LIMIT)return;
        if(bit_get(s->down,event->code)){++s->ignored_repeats;return;}
        bit_set(s->down,event->code,1);bit_set(s->latched,event->code,1);++s->key_events;
        return;
    case FGO_HOST_KEY_UP:
        if(!event->code || event->code>=FGO_KEY_LIMIT || !bit_get(s->down,event->code))return;
        bit_set(s->down,event->code,0);++s->key_events;
        return;
    case FGO_HOST_FOCUS_LOST:
        /* Nothing stays held behind an unfocused window, including presses not yet sampled. */
        memset(s->down,0,sizeof s->down);memset(s->latched,0,sizeof s->latched);
        if(s->focused)++s->focus_losses;
        s->focused=0;
        return;
    case FGO_HOST_FOCUS_GAINED:
        s->focused=1;
        return;
    default:
        return;
    }
}
void fgo_game_input_pad(fgo_game_input *s,const fgo_gamepad_state *pad) {
    if(!s || s->initialized!=1)return;
    fgo_gamepad_state next={0};
    if(pad && pad->connected){
        next=*pad;next.connected=1;next.buttons&=(uint32_t)FGO_PAD_BUTTON_MASK&~(uint32_t)(FGO_PAD_LEFT_TRIGGER|FGO_PAD_RIGHT_TRIGGER);
        /* A backend may hand over anything; a non-finite axis is treated as centred. */
        float *axes[6]={&next.left_x,&next.left_y,&next.right_x,&next.right_y,&next.left_trigger,&next.right_trigger};
        for(unsigned i=0;i<6;++i){
            float v=*axes[i];
            if(!(v==v) || v>1e30f || v<-1e30f)v=0.0f;
            const float low=i<4?-1.0f:0.0f;
            *axes[i]=v<low?low:v>1.0f?1.0f:v;
        }
    }
    if(next.connected && !s->pad.connected)++s->pad_connects;
    if(!next.connected && s->pad.connected)++s->pad_disconnects;
    s->pad=next;
}
static int key_active(const fgo_game_input *s,uint32_t code) { return bit_get(s->down,code) || bit_get(s->latched,code); }
static int keys_active(const fgo_game_input *s,const uint16_t keys[FGO_GAME_BINDING_KEYS]) {
    for(unsigned k=0;k<FGO_GAME_BINDING_KEYS;++k)if(key_active(s,keys[k]))return 1;
    return 0;
}
static void unit_clamp(float *x,float *y) {
    const float length=sqrtf(*x * *x + *y * *y);
    if(length>1.0f){*x/=length;*y/=length;}
}
fgo_status fgo_game_input_step(fgo_game_input *s,uint64_t frame,fgo_game_input_frame *out) {
    if(!s || s->initialized!=1 || !out)return FGO_INVALID;
    if(s->frame_ready && frame==s->last_frame){*out=s->last;return FGO_OK;}
    if(s->frame_ready && frame<s->last_frame)return FGO_INVALID;
    const fgo_game_bindings *b=&s->bindings;
    fgo_game_input_frame next={0};
    uint32_t held=0;
    float key_x=0.0f,key_y=0.0f,pad_x=0.0f,pad_y=0.0f;

    if(b->keyboard_enabled){
        /* Opposite directions cancel; a diagonal has length one, as a full lever deflection has. */
        key_x=(float)(keys_active(s,b->move_keys[FGO_MOVE_RIGHT])-keys_active(s,b->move_keys[FGO_MOVE_LEFT]));
        key_y=(float)(keys_active(s,b->move_keys[FGO_MOVE_UP])-keys_active(s,b->move_keys[FGO_MOVE_DOWN]));
        unit_clamp(&key_x,&key_y);
        for(unsigned i=0;i<FGO_ACTION_COUNT;++i)if(keys_active(s,b->action_keys[i])){held|=1u<<i;next.keyboard_active=1;}
        if(key_x!=0.0f || key_y!=0.0f)next.keyboard_active=1;
    }
    if(b->pad_enabled && s->pad.connected && (s->focused || b->pad_background)){
        uint32_t buttons=s->pad.buttons;
        if(s->pad.left_trigger>=b->trigger_threshold)buttons|=FGO_PAD_LEFT_TRIGGER;
        if(s->pad.right_trigger>=b->trigger_threshold)buttons|=FGO_PAD_RIGHT_TRIGGER;
        for(unsigned i=0;i<FGO_ACTION_COUNT;++i)if(buttons&b->action_pad[i]){held|=1u<<i;next.pad_active=1;}
        float x=b->pad_move_stick?s->pad.right_x:s->pad.left_x,y=b->pad_move_stick?s->pad.right_y:s->pad.left_y;
        const float length=sqrtf(x*x+y*y);
        if(length>b->pad_deadzone){
            /* Radial dead zone, rescaled so that movement starts from zero at its edge. */
            float scaled=(length-b->pad_deadzone)/(b->pad_outer-b->pad_deadzone);
            if(scaled>1.0f)scaled=1.0f;
            pad_x=x/length*scaled;pad_y=y/length*scaled;
        }
        if(b->pad_dpad_moves){
            float dx=(float)(!!(buttons&FGO_PAD_DPAD_RIGHT)-!!(buttons&FGO_PAD_DPAD_LEFT));
            float dy=(float)(!!(buttons&FGO_PAD_DPAD_UP)-!!(buttons&FGO_PAD_DPAD_DOWN));
            unit_clamp(&dx,&dy);
            if(dx*dx+dy*dy>pad_x*pad_x+pad_y*pad_y){pad_x=dx;pad_y=dy;}
        }
        if(pad_x!=0.0f || pad_y!=0.0f)next.pad_active=1;
    }
    /* Two devices never add up: the larger deflection wins, and an action held on both is one action. */
    if(key_x*key_x+key_y*key_y>=pad_x*pad_x+pad_y*pad_y){next.move_x=key_x;next.move_y=key_y;}
    else {next.move_x=pad_x;next.move_y=pad_y;}
    next.held=held;next.pressed=held&~s->previous_held;next.released=s->previous_held&~held;
    s->previous_held=held;
    memset(s->latched,0,sizeof s->latched);
    s->last=next;s->last_frame=frame;s->frame_ready=1;++s->frames;
    *out=next;return FGO_OK;
}
