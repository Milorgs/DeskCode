#include "desk.hpp"
#include "tasks.hpp"
#include "mcp.hpp"
#include "ui.hpp"
#ifndef _WIN32
#include <termios.h>
#include <unistd.h>
#endif
#include <openssl/rand.h>
#include <chrono>
#include <cerrno>
#include <cstring>
#include <cctype>
#include <cstdio>
#include <mutex>
#include <stdexcept>
std::atomic<int> interrupted{0};
std::atomic<bool> background_requested{false};
std::atomic<bool> input_closed{false};
std::string elapsed_label(double seconds){
    auto elapsed=static_cast<unsigned long long>(seconds>0?seconds:0);
    char text[64];
    if(elapsed<60)snprintf(text,sizeof text,"%llus",elapsed);
    else snprintf(text,sizeof text,"%llum %02llus",elapsed/60,elapsed%60);
    return text;
}
// Compact token counts: 980, 12.4k, 1.2M.
std::string token_label(std::uint64_t tokens){
    char text[32];
    if(tokens<1000)snprintf(text,sizeof text,"%llu",static_cast<unsigned long long>(tokens));
    else if(tokens<1000000)snprintf(text,sizeof text,"%.1fk",tokens/1000.0);
    else snprintf(text,sizeof text,"%.1fM",tokens/1000000.0);
    return text;
}
static void draw_progress(App *app){
    const bool color=terminal_supports_color();
    if(app->progress_animated){
        const char *frame=ui_spinner(static_cast<size_t>(monotime()*9));
        fputs(color?ui_paint(Tone::Accent,frame).c_str():frame,stdout);
        fputc(' ',stdout);
    }
    fputs(app->progress_text.c_str(),stdout);
    if(app->thinking){
        std::string elapsed=elapsed_label(monotime()-app->thinking_started);
        fputc(' ',stdout);
        fputs(ui_paint(Tone::Dim,elapsed).c_str(),stdout);
    }
}
void progress_clear(App *app){
    if(!app||app->quiet_human)return;
    if(app->progress_visible){
#ifdef _WIN32
        fputs(app->progress_animated?"\r\033[2K":"\r                              \r",stdout);
#else
        fputs("\r\033[2K",stdout);
#endif
        fflush(stdout);app->progress_visible=false;
    }
}
void progress(App *app,const char *text){
    if(!app||app->quiet_human)return;
    progress_clear(app);
    // The controller renders the live timer without touching the input line.
    if(app->thinking&&app->conversation_worker&&app->task_events>=0)return;
    app->progress_text=text;
    if(app->task_events<0&&isatty(1)){
        app->progress_animated=terminal_supports_ansi()&&terminal_columns()>=24;
        app->progress_updated=monotime();
        draw_progress(app);
        app->progress_visible=true;
    }
    else {
        app->progress_animated=false;draw_progress(app);putchar('\n');
        // Remember that the last line printed is a status line, so an approval
        // panel that follows can replace it instead of stacking under it.
        app->progress_line=true;
    }
    fflush(stdout);
}
void progress_tick(App *app){
    if(!app||app->quiet_human||!app->progress_visible||!app->progress_animated||app_cancelled(app))return;
    const double now=monotime();
    if(now-app->progress_updated<0.2)return;
    app->progress_updated=now;
    fputs("\r\033[2K",stdout);draw_progress(app);
    fflush(stdout);
}
J *obj(void){
    return json_object_new_object();
}
J *arr(void){
    return json_object_new_array();
}
J *str(const char *s){
    return json_object_new_string(s?s:"");
}
J *get(J *j,const char *key){
    J *v=NULL;
    if(j&&json_object_is_type(j,json_type_object))json_object_object_get_ex(j,key,&v);
    return v;
}
const char *sget(J *j,const char *key){
    J *v=get(j,key);
    return v&&json_object_is_type(v,json_type_string)?json_object_get_string(v):"";
}
int iget(J *j,const char *key,int fallback){
    J *v=get(j,key);
    return v&&json_object_is_type(v,json_type_int)?json_object_get_int(v):fallback;
}
bool bget(J *j,const char *key){
    return json_object_get_boolean(get(j,key));
}
bool tool_failed(J *r){
    J *accepted=get(r,"accepted");
    return get(r,"error")||bget(r,"denied")||bget(r,"timed_out")||iget(r,"exit_code",0)!=0||(accepted&&!json_object_get_boolean(accepted));
}
bool valid_utf8(std::string_view text) noexcept {
    const auto *p=reinterpret_cast<const unsigned char *>(text.data());
    const size_t len=text.size();
    for(size_t i=0;i<len;){
        while(i+8<=len){
            std::uint64_t word=0;
            memcpy(&word,p+i,sizeof word);
            if(word&0x8080808080808080ULL)break;
            i+=8;
        }
        if(i>=len)break;
        const unsigned char c=p[i];
        if(c<0x80){i++;continue;}
        const size_t width=(c>=0xc2&&c<=0xdf)?2:(c>=0xe0&&c<=0xef)?3:(c>=0xf0&&c<=0xf4)?4:0;
        if(!width||width>len-i)return false;
        for(size_t k=1;k<width;k++)if((p[i+k]&0xc0)!=0x80)return false;
        if(width>=3){
            const unsigned char next=p[i+1];
            if((c==0xe0&&next<0xa0)||(c==0xed&&next>=0xa0)||(c==0xf0&&next<0x90)||(c==0xf4&&next>=0x90))return false;
        }
        i+=width;
    }
    return true;
}
void put(J *j,const char *key,J *v){
    json_object_object_add(j,key,v);
}
void add(J *j,J *v){
    json_object_array_add(j,v);
}
J *copy(J *j){
    J *v=NULL;
    if(j&&json_object_deep_copy(j,&v,NULL)!=0)return NULL;
    return v;
}
J *err(const char *m){
    J *v=obj();
    put(v,"error",str(m));
    return v;
}
void seterr(App *a,const char *m){
    snprintf(a->error,sizeof a->error,"%s",m);
}
double monotime(){return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();}
void id_string(char out[33]){unsigned char bytes[16];if(RAND_bytes(bytes,16)!=1)throw std::runtime_error("Random generation failed");hex_encode_lower(bytes,16,out);}
void app_cleanup(App *a){
    subagents_destroy(a);
    shells_destroy(a);
    lsp_destroy(a);
    mcp_close(*a);
    a->api_http.reset();
    desktop_destroy(a);
    json_object_put(a->store);
    json_object_put(a->config);
    json_object_put(a->messages);
    json_object_put(a->trace);
    json_object_put(a->todos);
    json_object_put(a->extra_mcp);
    a->extra_mcp=nullptr;
    a->todos=nullptr;
    a->trace=nullptr;
}
size_t alen(J *j){
    return j&&json_object_is_type(j,json_type_array)?json_object_array_length(j):0;
}
J *at(J *j,size_t index){
    return j&&json_object_is_type(j,json_type_array)?json_object_array_get_idx(j,index):NULL;
}
int path_suffix(char out[PATH_MAX],const char *base,const char *suffix){
    size_t n=strlen(base),m=strlen(suffix);
    if(n+m>=PATH_MAX){
        out[0]=0;
        return -1;
    }
    memcpy(out,base,n);
    memcpy(out+n,suffix,m+1);
    return 0;
}
const char *permission_name(const App &app){
    return tr(app.yes?"完全访问权限":app.auto_edit?"帮我批准":"请求批准");
}
const char *reasoning_name(const char *effort){
    if(!strcmp(effort,"none"))return tr("关闭");
    if(!strcmp(effort,"minimal"))return tr("最低");
    if(!strcmp(effort,"low"))return tr("低");
    if(!strcmp(effort,"medium"))return tr("中");
    if(!strcmp(effort,"high"))return tr("高");
    if(!strcmp(effort,"xhigh"))return tr("极高");
    if(!strcmp(effort,"max"))return tr("最大");
    return tr("服务商默认（未指定）");
}
bool approval_required(const App &app,Operation operation){
    return !app.yes&&!(app.auto_edit&&operation==Operation::FileEdit);
}
std::vector<std::string> approval_choices(bool preview,bool allow_session_rule){
    std::vector<std::string> items{tr("允许"),tr("拒绝")};
    if(preview)items.emplace_back(tr("查看完整操作"));
    if(allow_session_rule)items.emplace_back(tr("本对话允许同类"));
    items.emplace_back(tr("取消"));
    return items;
}
int approve(App *a,const char *description,Operation operation,const char *title){
    if(app_cancelled(a))return 0;
    if(!approval_required(*a,operation)){if(a->verbose)printf("\n%s\n",description);return 1;}
    if(a->approval_hook)return a->approval_hook(title?title:"",description,static_cast<int>(operation));
    progress_clear(a);
    bool compact=!a->verbose&&(a->task_events<0||a->conversation_worker);
    // One panel per request, like a permission dialog: the operation kind on
    // the top edge, what will run inside, and the question at the bottom. The
    // choices are drawn directly beneath it, so nothing is shown twice.
    // A worker's "Running a command…" line is now redundant: the panel names
    // the operation. Erase it when it is the line just above.
    if(a->progress_line&&a->task_events>=0&&a->conversation_worker){
        fputs("\033[1A\r\033[2K",stdout);
        a->progress_line=false;
    }
    auto preview=[&](bool truncate){
        std::string body(description);
        if(truncate){
            // The compact view shows only the summary line (command, or the
            // file and its size); "Show full operation" reveals the rest.
            size_t cut=body.find('\n');
            if(cut==std::string::npos)cut=body.size();
            if(cut>300)cut=300;
            while(cut&&cut<body.size()&&(static_cast<unsigned char>(body[cut])&0xc0)==0x80)cut--;
            if(cut<body.size()){body.resize(cut);body+="…";}
        }
        const int columns=terminal_columns();
        const int width=columns>0?std::min(std::max(columns-6,36),94):0;
        std::string heading=title&&*title?title:tr("需要批准");
        putchar('\n');
        if(width>=36){
            std::string panel=ui_box(heading,body+"\n\n"+tr("是否允许此次操作？"),width);
            // Tint the frame so the request stands out from the transcript.
            size_t start=0;
            while(start<panel.size()){
                auto end=panel.find('\n',start);
                auto line=panel.substr(start,end==std::string::npos?std::string::npos:end-start);
                fputs("  ",stdout);
                fputs(line.c_str(),stdout);
                putchar('\n');
                if(end==std::string::npos)break;
                start=end+1;
            }
        }else{
            fputs(ui_paint(Tone::Warning,heading).c_str(),stdout);
            putchar('\n');
            puts(body.c_str());
        }
        fflush(stdout);
    };
    preview(compact);
    if(a->task_events<0&&!isatty(STDIN_FILENO)){a->approval_unavailable=true;return 0;}
    bool yes=false;
    const bool allow_rule=(operation==Operation::Shell);
    bool show_preview=compact;
    for(;;){
        fflush(stdout);
        task_event(*a,allow_rule?'A':'a');
        if(a->task_events<0){
            if(auto choice=terminal_choice(approval_choices(show_preview,allow_rule),0,1,{},true)){
                if(show_preview&&*choice==3){show_preview=false;preview(false);continue;}
                if(allow_rule&&*choice==(show_preview?4:3)){
                    remember_allowed_command(*a,description);
                    yes=true;
                    break;
                }
                yes=*choice==1;
                break;
            }
        }
        const char *prompt=a->task_events>=0&&!a->conversation_worker
            ?tr("等待批准此次操作。")
            :allow_rule
                ?(compact?tr("请求批准：[1] 允许 [2] 拒绝 [3] 查看完整操作 [4] 本对话允许同类 [0] 取消：")
                         :tr("允许此次操作？[1] 允许 [2] 拒绝 [4] 本对话允许同类 [0] 取消："))
                :(compact?tr("请求批准：[1] 允许 [2] 拒绝 [3] 查看完整操作 [0] 取消：")
                         :tr("允许此次操作？[1] 允许 [2] 拒绝 [0] 取消："));
#ifndef _WIN32
        // When the controller answers on our behalf, its digit must not be
        // echoed into the transcript.
        struct termios saved{};bool quiet=false;
        if(a->guided_approval&&isatty(STDIN_FILENO)&&!tcgetattr(STDIN_FILENO,&saved)){
            struct termios mode=saved;mode.c_lflag&=~static_cast<tcflag_t>(ECHO);
            quiet=!tcsetattr(STDIN_FILENO,TCSANOW,&mode);
        }
#endif
        char *value=input(a->guided_approval?"":prompt,nullptr,false);
#ifndef _WIN32
        if(quiet)tcsetattr(STDIN_FILENO,TCSANOW,&saved);
#endif
        if(value&&compact&&!strcmp(value,"3")){free(value);preview(false);continue;}
        if(value&&allow_rule&&(!strcmp(value,"4")||(!compact&&a->guided_approval&&!strcmp(value,"3")))){
            remember_allowed_command(*a,description);
            yes=true;
            free(value);
            break;
        }
        yes=value&&!strcmp(value,"1");free(value);break;
    }
    task_event(*a,'r');
    // A conversation worker's progress is in the controller's status line.
    if(yes&&!a->verbose&&!(a->conversation_worker&&a->guided_approval))progress(a,tr("正在执行操作…"));
    return yes;
}

J *load_tokens(const App &app){
    char path[PATH_MAX];
    if(path_suffix(path,app.config_dir,"/token-usage.json"))return nullptr;
    std::unique_ptr<char,decltype(&free)> data(read_bytes(path,1048576,nullptr),free);
    if(!data)return errno==ENOENT?obj():nullptr;
    JsonPtr usage(json_tokener_parse(data.get()));
    return json_object_is_type(usage.get(),json_type_object)?usage.release():nullptr;
}

std::uint64_t model_tokens(J *usage,J *config){
    return json_object_get_uint64(get(get(usage,sget(config,"profile")),sget(config,"model")));
}

bool record_tokens(App &app,J *config,std::uint64_t amount){
    if(!amount)return true;
    if(!*app.config_dir||mkdirs(app.config_dir,0700))return false;
    static std::mutex process_token_mutex;
    std::lock_guard guard_proc(process_token_mutex);
    ResourceLock lock(app.config_dir);
    if(!lock.acquired())return false;
    JsonPtr usage(load_tokens(app));
    char path[PATH_MAX];
    if(!usage||path_suffix(path,app.config_dir,"/token-usage.json"))return false;
    const char *profile=sget(config,"profile");
    J *models=get(usage.get(),profile);
    if(!models){models=obj();put(usage.get(),profile,models);}
    if(!json_object_is_type(models,json_type_object))return false;
    auto total=add_tokens(model_tokens(usage.get(),config),amount);
    put(models,sget(config,"model"),json_object_new_uint64(total));
    size_t text_len=0;
    const char *text=json_object_to_json_string_length(usage.get(),JSON_C_TO_STRING_PLAIN,&text_len);
    return text_len<=1048576&&atomic_file(path,text,text_len,0600)==0;
}

std::string clean_secret_input(std::string_view raw){
    std::string out;
    out.reserve(raw.size());
    static constexpr std::string_view bp_start="\033[200~",bp_end="\033[201~";
    while(!raw.empty()){
        if(raw.starts_with(bp_start)){raw.remove_prefix(bp_start.size());continue;}
        if(raw.starts_with(bp_end)){raw.remove_prefix(bp_end.size());continue;}
        char ch=raw.front();
        raw.remove_prefix(1);
        if(ch!='\r'&&ch!='\n')out+=ch;
    }
    auto first=out.find_first_not_of(" \t");
    if(first==std::string_view::npos)return {};
    auto last=out.find_last_not_of(" \t");
    return out.substr(first,last-first+1);
}

std::string sanitize_utf8(std::string_view data){
    if(valid_utf8(data))return std::string(data);
    std::string safe;
    const size_t len=data.size();
    safe.reserve(len);
    for(size_t i=0;i<len;){
        const auto c=static_cast<unsigned char>(data[i]);
        if(c<0x80){safe+=static_cast<char>(c);i++;continue;}
        const size_t width=(c>=0xc2&&c<=0xdf)?2:(c>=0xe0&&c<=0xef)?3:(c>=0xf0&&c<=0xf4)?4:0;
        bool valid=width&&i+width<=len;
        for(size_t k=1;valid&&k<width;k++)if((static_cast<unsigned char>(data[i+k])&0xc0)!=0x80)valid=false;
        if(valid&&width==3&&((c==0xe0&&static_cast<unsigned char>(data[i+1])<0xa0)||(c==0xed&&static_cast<unsigned char>(data[i+1])>=0xa0)))valid=false;
        if(valid&&width==4&&((c==0xf0&&static_cast<unsigned char>(data[i+1])<0x90)||(c==0xf4&&static_cast<unsigned char>(data[i+1])>=0x90)))valid=false;
        if(valid){safe.append(data.data()+i,width);i+=width;}
        else{safe+="\xef\xbf\xbd";i++;}
    }
    return safe;
}

std::string latest_command_line(std::string_view chunk){
    while(!chunk.empty()&&(chunk.back()=='\n'||chunk.back()=='\r'||chunk.back()==' '))chunk.remove_suffix(1);
    if(chunk.empty())return {};
    auto pos=chunk.find_last_of("\r\n");
    std::string_view raw=pos==std::string_view::npos?chunk:chunk.substr(pos+1);
    std::string clean;
    clean.reserve(raw.size());
    bool sp=false;
    for(size_t i=0;i<raw.size();){
        auto c=static_cast<unsigned char>(raw[i]);
        if(c==0x1b&&i+1<raw.size()&&raw[i+1]=='['){
            i+=2;
            while(i<raw.size()&&!(raw[i]>='@'&&raw[i]<='~'))i++;
            if(i<raw.size())i++;
            continue;
        }
        if(c<32||c==127){
            if(c=='\t'&&!clean.empty())sp=true;
            i++;
            continue;
        }
        if(c==' '){if(!clean.empty())sp=true;i++;continue;}
        if(sp){clean+=' ';sp=false;}
        clean+=static_cast<char>(c);
        i++;
    }
    size_t used=0;
    clean=display_utf8(clean,used,true);
    if(clean.size()>72){
        size_t cut=72;
        while(cut>0&&(static_cast<unsigned char>(clean[cut])&0xc0)==0x80)--cut;
        clean.resize(cut);
        clean+="…";
    }
    return clean;
}

// Worker output is shown as it arrives. Invalid bytes become U+FFFD instead of
// stalling the transcript; a sequence cut at the end waits for the rest unless
// the worker has stopped producing output (final), when it becomes U+FFFD too.
std::string display_utf8(std::string_view text,size_t &used,bool final){
    if(final&&valid_utf8(text)){used=text.size();return std::string(text);}
    std::string shown;
    shown.reserve(text.size());
    size_t i=0;
    while(i<text.size()){
        const auto c=static_cast<unsigned char>(text[i]);
        if(c<0x80){
            size_t run=i+1;
            while(run<text.size()&&static_cast<unsigned char>(text[run])<0x80)run++;
            shown.append(text.data()+i,run-i);
            i=run;
            continue;
        }
        const size_t width=c>=0xc2&&c<=0xdf?2:c>=0xe0&&c<=0xef?3:c>=0xf0&&c<=0xf4?4:0;
        if(!width){shown+="\xEF\xBF\xBD";i++;continue;}
        size_t have=1;
        while(have<width&&i+have<text.size()&&(static_cast<unsigned char>(text[i+have])&0xc0)==0x80)have++;
        if(have==width&&valid_utf8(text.substr(i,width))){shown.append(text.substr(i,width));i+=width;continue;}
        if(i+have==text.size()&&have<width){
            const auto second=have>1?static_cast<unsigned char>(text[i+1]):0;
            const bool impossible=have>1&&((c==0xe0&&second<0xa0)||(c==0xed&&second>=0xa0)||(c==0xf0&&second<0x90)||(c==0xf4&&second>=0x90));
            if(!impossible&&!final)break;
            if(!impossible){shown+="\xEF\xBF\xBD";i+=have;continue;}
        }
        shown+="\xEF\xBF\xBD";
        i++;
    }
    used=i;
    return shown;
}

bool sensitive_env(std::string_view key,std::string_view value){
    // Indexed Git overrides are a single block; values can contain credentials.
    if(key=="GIT_CONFIG_COUNT"||key.starts_with("GIT_CONFIG_VALUE_"))return true;
    auto contains_ci=[](std::string_view hay,std::string_view needle){
        if(hay.size()<needle.size())return false;
        for(size_t i=0;i+needle.size()<=hay.size();i++){
            bool ok=true;
            for(size_t k=0;k<needle.size()&&ok;k++)
                ok=std::toupper(static_cast<unsigned char>(hay[i+k]))==static_cast<unsigned char>(needle[k]);
            if(ok)return true;
        }
        return false;
    };
    for(const char *marker:{"KEY","TOKEN","SECRET","PASSWORD","PASSWD","CREDENTIAL","COOKIE"})
        if(contains_ci(key,marker))return true;
    // Personal access tokens are commonly named GH_PAT, ADO_PAT and the like.
    if(key.size()>4&&contains_ci(key.substr(key.size()-4),"_PAT"))return true;
    // Proxy settings stay: without them an authenticated proxy blocks every
    // network command.
    if(key.size()>=5&&contains_ci(key.substr(key.size()-5),"PROXY"))return false;
    // Connection strings such as DATABASE_URL=postgres://user:pw@host carry the
    // password in the value.
    const size_t scheme=value.find("://");
    if(scheme!=std::string_view::npos){
        std::string_view authority=value.substr(scheme+3);
        authority=authority.substr(0,authority.find_first_of("/?#"));
        const size_t at=authority.rfind('@');
        if(at!=std::string_view::npos&&authority.substr(0,at).find(':')!=std::string_view::npos)return true;
    }
    return false;
}

J *denied_result(App *a,const char *refusal){
    // Headless runs end up here when approval was needed but nobody could be
    // asked; saying the user refused would mislead the model and scripts.
    J *r=err(a&&a->approval_unavailable?tr("需要批准，但当前没有可交互的终端，操作未执行。"):refusal);
    put(r,"denied",json_object_new_boolean(1));
    if(a&&!a->approval_feedback.empty()){
        // The user's reason goes to the model as written; the turn continues.
        put(r,"user_feedback",str(a->approval_feedback.c_str()));
        a->approval_feedback.clear();
    }
    return r;
}

J *json_number(double value){
    // json-c prints doubles with 17 significant digits (2.8999999999999999);
    // ten keep every real digit of a cost or a rounded duration.
    char text[40];
    snprintf(text,sizeof text,"%.10g",value);
    return json_object_new_double_s(value,text);
}
