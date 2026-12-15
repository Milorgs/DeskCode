#include "desk.hpp"
#include <curl/curl.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#ifndef _WIN32
#include <unistd.h>
#endif
static char *trim(char *s){
    while(isspace((unsigned char)*s))s++;
    char *e=s+strlen(s);
    while(e>s&&isspace((unsigned char)e[-1]))*--e=0;
    return s;
}
static J *parse_value(const char *s){
    struct json_tokener *tok=json_tokener_new();
    size_t length=strlen(s);
    J *v=json_tokener_parse_ex(tok,s,(int)length+1);
    bool ok=json_tokener_get_error(tok)==json_tokener_success;
    size_t end=json_tokener_get_parse_end(tok);
    if(end>length)end=length;
    while(isspace((unsigned char)s[end]))end++;
    if(s[end]&&s[end]!='#')ok=false;
    json_tokener_free(tok);
    if(!ok){
        json_object_put(v);
        return NULL;
    }
    return v;
}
J *config_default(const char *name){
    J *c=obj();
    put(c,"profile",str(name));
    put(c,"base_url",str("https://api.openai.com/v1"));
    put(c,"model",str(""));
    put(c,"api_key",str(""));
    put(c,"protocol",str("openai"));
    put(c,"max_tokens",json_object_new_int(4096));
    put(c,"anthropic_version",str("2023-06-01"));
    return c;
}
int config_name_valid(const char *name){
    size_t n=strlen(name);
    if(!n||n>160)return 0;
    int count=0;
    for(const unsigned char *p=(const unsigned char *)name;*p;p++){
        if(*p<128&&!isalnum(*p)&&*p!='_'&&*p!='-')return 0;
        if((*p&0xc0)!=0x80)count++;
    }
    return count<=40;
}
int normalize_base_url(App *a,J *c){
    const char *raw=sget(c,"base_url"),*protocol=sget(c,"protocol");
    char *url=strdup(raw);
    if(!url)return -1;
    size_t n=strlen(url);
    while(n&&isspace((unsigned char)url[n-1]))url[--n]=0;
    char *start=url;
    while(isspace((unsigned char)*start))start++;
    const char *suffix=!strcmp(protocol,"anthropic")?"/messages":"/chat/completions";
    n=strlen(start);
    while(n&&start[n-1]=='/')start[--n]=0;
    size_t k=strlen(suffix);
    if(n>=k&&!strcmp(start+n-k,suffix))start[n-=k]=0;
    CURLU *u=curl_url();
    CURLUcode rc=curl_url_set(u,CURLUPART_URL,start,0);
    char *scheme=NULL,*host=NULL,*part=NULL;
    bool valid=rc==CURLUE_OK;
    if(valid){
        curl_url_get(u,CURLUPART_SCHEME,&scheme,0);
        curl_url_get(u,CURLUPART_HOST,&host,0);
    }
    if(!scheme||!host)valid=false;
    if(valid&&strcmp(scheme,"https")&&!( !strcmp(scheme,"http")&&(!strcmp(host,"localhost")||!strcmp(host,"127.0.0.1")||!strcmp(host,"[::1]"))))valid=false;
    CURLUPart forbidden[]={
        CURLUPART_USER,CURLUPART_PASSWORD,CURLUPART_QUERY,CURLUPART_FRAGMENT
    };
    for(size_t i=0;valid&&i<4;i++){
        if(curl_url_get(u,forbidden[i],&part,0)==CURLUE_OK){
            valid=false;
            curl_free(part);
            part=NULL;
        }
    }
    char *path=NULL;
    if(valid)curl_url_get(u,CURLUPART_PATH,&path,0);
    if(valid&&path&&(!strcmp(path+strlen(path)-(strlen(path)>=9?9:0),"/messages")||strstr(path,"/chat/completions")||strstr(path,"/responses")))valid=false;
    if(valid){
        char normalized[4096];
        if(!strcmp(protocol,"anthropic")&&(!path||!strcmp(path,"/")))snprintf(normalized,sizeof normalized,"%s/v1",start);
        else snprintf(normalized,sizeof normalized,"%s",start);
        if(strlen(start)>3900)valid=false;
        else put(c,"base_url",str(normalized));
    }
    curl_free(scheme);
    curl_free(host);
    curl_free(path);
    curl_url_cleanup(u);
    free(url);
    if(!valid){
        seterr(a,tr("API 地址无效：使用 HTTPS（本机可 HTTP），并确保地址与接口类型匹配。禁止地址携带凭据或查询参数。"));
        return -1;
    }
    return 0;
}
bool valid_reasoning_effort(J *config,J *value){
    if(!value)return true;
    if(!json_object_is_type(value,json_type_string))return false;
    std::string_view effort=json_object_get_string(value);
    if(effort=="minimal"&&!strcmp(sget(config,"protocol"),"anthropic"))return false;
    return effort.empty()||effort=="none"||effort=="minimal"||effort=="low"||effort=="medium"
        ||effort=="high"||effort=="xhigh"||effort=="max";
}
int config_valid(App *a,J *c){
    if(!config_name_valid(sget(c,"profile"))){
        seterr(a,tr("配置名称不能为空，最多 40 字，不含空格或路径符号。"));
        return -1;
    }
    const char *protocol=sget(c,"protocol");
    if(strcmp(protocol,"openai")&&strcmp(protocol,"anthropic")){
        seterr(a,tr("接口类型应为 openai 或 anthropic。"));
        return -1;
    }
    if(!*sget(c,"model")||!*sget(c,"api_key")){
        seterr(a,tr("请先添加模型并填写 API Key。"));
        return -1;
    }
    const char *key=sget(c,"api_key");
    for(;*key;key++)if((unsigned char)*key<32||*key==127){
        seterr(a,tr("密钥包含无效字符。"));
        return -1;
    }
    if(!valid_reasoning_effort(c,get(c,"reasoning_effort"))){
        seterr(a,tr("推理档位与接口不兼容，请重新选择或恢复服务商默认。"));return -1;
    }
    int tokens=iget(c,"max_tokens",4096);
    if(tokens<1||tokens>65536){
        seterr(a,tr("max_tokens 必须为 1–65536。"));
        return -1;
    }
    const char *version=sget(c,"anthropic_version");
    if(strlen(version)!=10||version[4]!='-'||version[7]!='-'){
        seterr(a,tr("API 版本格式应为 YYYY-MM-DD。"));
        return -1;
    }
    for(int i=0;i<10;i++)if(i!=4&&i!=7&&!isdigit((unsigned char)version[i])){
        seterr(a,tr("API 版本格式无效。"));
        return -1;
    }
    return normalize_base_url(a,c);
}
static J *legacy_store(App *a){
    char path[PATH_MAX];
    if(path_suffix(path,a->config_dir,"/config.toml"))return NULL;
    size_t length=0;
    char *text=read_bytes(path,262144,&length);
    J *store=obj(),*profiles=obj();
    put(store,"profiles",profiles);
    put(store,"active_profile",str("default"));
    J *entry=NULL;
    if(!text){
        if(errno!=ENOENT){
            json_object_put(store);
            seterr(a,tr("无法读取旧配置。"));
            return NULL;
        }
        return store;
    }
    char *save=NULL;
    for(char *line=strtok_r(text,"\n",&save);line;line=strtok_r(NULL,"\n",&save)){
        char *s=trim(line);
        if(!*s||*s=='#')continue;
        if(*s=='['){
            entry=NULL;
            if(!strcmp(s,"[model]")){
                entry=config_default("default");
                put(profiles,"default",entry);
            }
            else if(!strncmp(s,"[profiles.",10)){
                char *end=strrchr(s,']');
                if(!end)goto bad;
                *end=0;
                J *name=parse_value(s+10);
                if(!name||!json_object_is_type(name,json_type_string)){
                    json_object_put(name);
                    goto bad;
                }
                const char *n=json_object_get_string(name);
                entry=config_default(n);
                put(profiles,n,entry);
                json_object_put(name);
            }
            else goto bad;
            continue;
        }
        char *equals=strchr(s,'=');
        if(!equals)goto bad;
        *equals=0;
        char *key=trim(s);
        J *value=parse_value(trim(equals+1));
        if(!value)goto bad;
        if(entry){
            put(entry,!strcmp(key,"name")?"model":key,value);
        }
        else if(!strcmp(key,"active_profile")){
            put(store,key,value);
        }
        else{
            json_object_put(value);
            goto bad;
        }
    }
    free(text);
    {
    if(path_suffix(path,a->config_dir,"/auth.json")){
        json_object_put(store);
        return NULL;
    }
    char *auth_text=read_bytes(path,262144,NULL);
    J *auth=NULL;
    if(auth_text){
        auth=json_tokener_parse(auth_text);
        free(auth_text);
        if(!auth||!json_object_is_type(auth,json_type_object)){
            json_object_put(auth);
            json_object_put(store);
            seterr(a,tr("旧密钥文件无效，未修改原文件。"));
            return NULL;
        }
    }
    else if(errno!=ENOENT){
        json_object_put(store);
        seterr(a,tr("无法读取旧密钥文件。"));
        return NULL;
    }
    json_object_object_foreach(profiles,name,c){
        const char *key=sget(get(auth,"profiles"),name);
        if(!*key&&!strcmp(name,"default"))key=sget(auth,"api_key");
        put(c,"api_key",str(key));
    }
    json_object_put(auth);
    return store;
    }
    bad: free(text);
    json_object_put(store);
    seterr(a,tr("旧 TOML 配置包含无法迁移的格式，原文件未改动。请检查配置格式。"));
    return NULL;
}
int store_load(App *a){
    json_object_put(a->store);
    a->store=nullptr;
    json_object_put(a->config);
    a->config=nullptr;
    std::string base_path=config_base();
    const char *base=base_path.c_str();
    if(snprintf(a->config_dir,sizeof a->config_dir,"%s/desk-agent",base)>=(int)sizeof a->config_dir){
        seterr(a,tr("配置目录路径过长。"));
        return -1;
    }
    char path[PATH_MAX];
    if(path_suffix(path,a->config_dir,"/settings.json")){
        seterr(a,tr("配置目录路径过长。"));
        return -1;
    }
    char *text=read_bytes(path,524288,NULL);
    if(text){
        a->store=json_tokener_parse(text);
        free(text);
        if(!a->store||!json_object_is_type(get(a->store,"profiles"),json_type_object)||!json_object_is_type(get(a->store,"active_profile"),json_type_string)){
            seterr(a,tr("settings.json 格式无效。"));
            return -1;
        }
    }
    else{
        if(errno!=ENOENT){
            seterr(a,tr("无法读取配置文件。"));
            return -1;
        }
        a->store=legacy_store(a);
        if(!a->store)return -1;
    }
    const char *active=sget(a->store,"active_profile");
    J *saved=get(get(a->store,"profiles"),active);
    a->config=saved?copy(saved):config_default("default");
    const char *fields[]={
        "base_url","model","api_key","protocol"
    }
    ,*envs[]={
        "DESK_BASE_URL","DESK_MODEL","DESK_API_KEY","DESK_API_TYPE"
    };
    for(int i=0;i<4;i++){
        const char *v=env_value(envs[i]);
        if(!v||!*v)continue;
        if(strcmp(fields[i],"api_key")&&strcmp(v,sget(a->config,fields[i]))){
            json_object_object_del(a->config,"context_window");
            json_object_object_del(a->config,"reported_context_window");
        }
        put(a->config,fields[i],str(v));
    }
    return 0;
}
static int write_store(App *a,J *next){
    if(mkdirs(a->config_dir,0700)){
        seterr(a,tr("无法创建私有配置目录。"));
        return -1;
    }
    char path[PATH_MAX];
    if(path_suffix(path,a->config_dir,"/settings.json")){
        return -1;
    }
    const char *data=json_object_to_json_string_ext(next,JSON_C_TO_STRING_PRETTY);
    if(atomic_file(path,data,strlen(data),0600)){
        seterr(a,tr("保存配置失败，原设置未替换。"));
        return -1;
    }
    return 0;
}
int reorder_models(App *a,const std::vector<std::string> &order){
    JsonPtr next(copy(a->store));
    J *profiles=get(a->store,"profiles");
    J *sorted=obj();
    for(const auto &name:order)put(sorted,name.c_str(),copy(get(profiles,name.c_str())));
    put(next.get(),"profiles",sorted);
    if(write_store(a,next.get()))return -1;
    json_object_put(a->store);
    a->store=next.release();
    return 0;
}
bool same_model(J *left,J *right){
    if(!left||!right)return left==right;
    for(const char *field:{"profile","protocol","base_url","model","api_key"})
        if(strcmp(sget(left,field),sget(right,field)))return false;
    return true;
}
int save_config(App *a,J *c,bool clear_session){
    if(config_valid(a,c))return -1;
    const bool changed=!same_model(a->config,c);
    J *next=copy(a->store);
    if(a->conversation_id.empty())put(next,"active_profile",str(sget(c,"profile")));
    put(get(next,"profiles"),sget(c,"profile"),copy(c));
    if(write_store(a,next)){json_object_put(next);return -1;}
    J *selected=copy(c);
    json_object_put(a->store);
    a->store=next;
    json_object_put(a->config);
    a->config=selected;
    a->config_revision++;
    desktop_clear(a);
    if(clear_session&&changed)carry_context(*a);
    return 0;
}
int activate(App *a,const char *name){
    J *entry=get(get(a->store,"profiles"),name);
    if(!entry){
        seterr(a,tr("没有这个模型配置。"));
        return -1;
    }
    J *candidate=copy(entry);
    int rc=save_config(a,candidate);
    json_object_put(candidate);
    return rc;
}

// Ready-made provider entries so a first run needs only an API key. Every
// preset is a plain OpenAI-compatible or Anthropic endpoint; nothing is added
// to requests beyond what the user configures. The terminal's model setup and
// desk serve (DeskCode Desktop) offer the same list.
const std::vector<ProviderPreset> &provider_presets(){
    static const std::vector<ProviderPreset> presets={
        {"OpenAI接口","","openai","https://api.openai.com/v1","",""},
        {"Anthropic接口","","anthropic","https://api.anthropic.com/v1","",""},
        {"DeepSeek","deepseek","openai","https://api.deepseek.com/v1","deepseek-chat",""},
        {"Kimi（月之暗面）","kimi","openai","https://api.moonshot.cn/v1","",""},
        {"通义千问（阿里云百炼）","qwen","openai","https://dashscope.aliyuncs.com/compatible-mode/v1","qwen-plus",""},
        {"智谱 GLM","glm","openai","https://open.bigmodel.cn/api/paas/v4","glm-4-plus",""},
        {"硅基流动 SiliconFlow","siliconflow","openai","https://api.siliconflow.cn/v1","",""},
        {"OpenRouter","openrouter","openai","https://openrouter.ai/api/v1","",""},
        {"Ollama 本地模型","ollama","openai","http://127.0.0.1:11434/v1","","ollama"},
    };
    return presets;
}

const char *preset_id(const ProviderPreset &preset){
    return *preset.slug?preset.slug:preset.protocol;
}

// Whether two API addresses reach the same server: scheme, host and port.
bool same_endpoint(const char *left,const char *right){
    CURLU *a=curl_url(),*b=curl_url();
    char *h1=NULL,*h2=NULL,*s1=NULL,*s2=NULL,*p1=NULL,*p2=NULL;
    curl_url_set(a,CURLUPART_URL,left,0);
    curl_url_set(b,CURLUPART_URL,right,0);
    curl_url_get(a,CURLUPART_HOST,&h1,0);
    curl_url_get(b,CURLUPART_HOST,&h2,0);
    curl_url_get(a,CURLUPART_SCHEME,&s1,0);
    curl_url_get(b,CURLUPART_SCHEME,&s2,0);
    curl_url_get(a,CURLUPART_PORT,&p1,CURLU_DEFAULT_PORT);
    curl_url_get(b,CURLUPART_PORT,&p2,CURLU_DEFAULT_PORT);
    const bool same=h1&&h2&&s1&&s2&&p1&&p2&&!strcmp(h1,h2)&&!strcmp(s1,s2)&&!strcmp(p1,p2);
    for(char *part:{h1,h2,s1,s2,p1,p2})curl_free(part);
    curl_url_cleanup(a);
    curl_url_cleanup(b);
    return same;
}

// The address without credentials, query or fragment, for showing to clients.
std::string public_base_url(const char *url){
    CURLU *u=curl_url();
    std::string out;
    if(curl_url_set(u,CURLUPART_URL,url,0)==CURLUE_OK){
        curl_url_set(u,CURLUPART_USER,NULL,0);
        curl_url_set(u,CURLUPART_PASSWORD,NULL,0);
        curl_url_set(u,CURLUPART_QUERY,NULL,0);
        curl_url_set(u,CURLUPART_FRAGMENT,NULL,0);
        char *text=NULL;
        if(curl_url_get(u,CURLUPART_URL,&text,0)==CURLUE_OK&&text)out=text;
        curl_free(text);
    }
    curl_url_cleanup(u);
    return out;
}

// Model configurations changed by desk serve's clients (DeskCode Desktop).
// Each change reads settings.json again first, so models added in the
// terminal meanwhile are kept, and follows the terminal's rules: a key
// never moves to another server, and a new model forgets the old window.
J *store_save_profile(App *a,const ProfileEdit &edit,int &status){
    status=500;
    if(store_load(a))return nullptr;
    status=400;
    J *profiles=get(a->store,"profiles");
    J *existing=nullptr;
    if(!edit.original.empty()){
        existing=get(profiles,edit.original.c_str());
        if(!existing){
            status=404;
            seterr(a,tr("没有这个模型配置。"));
            return nullptr;
        }
    }
    if(!config_name_valid(edit.name.c_str())){
        seterr(a,tr("配置名称不能为空，最多 40 字，不含空格或路径符号。"));
        return nullptr;
    }
    if(edit.name!=edit.original&&get(profiles,edit.name.c_str())){
        status=409;
        seterr(a,tr("配置名已存在，请选择另一个名称。"));
        return nullptr;
    }
    if(edit.protocol!="openai"&&edit.protocol!="anthropic"){
        seterr(a,tr("接口类型应为 openai 或 anthropic。"));
        return nullptr;
    }
    const ProviderPreset *preset=nullptr;
    for(const auto &item:provider_presets())
        if(!edit.preset.empty()&&edit.preset==preset_id(item))preset=&item;
    JsonPtr owner(existing?copy(existing):config_default(edit.name.c_str()));
    J *c=owner.get();
    const std::string old_protocol=sget(c,"protocol"),old_url=existing?sget(existing,"base_url"):"",old_model=existing?sget(existing,"model"):"";
    put(c,"profile",str(edit.name.c_str()));
    put(c,"protocol",str(edit.protocol.c_str()));
    if(edit.protocol!=old_protocol&&!valid_reasoning_effort(c,get(c,"reasoning_effort")))json_object_object_del(c,"reasoning_effort");
    const char *fallback=edit.protocol=="anthropic"?"https://api.anthropic.com/v1":"https://api.openai.com/v1";
    put(c,"base_url",str(edit.base_url.empty()?fallback:edit.base_url.c_str()));
    if(normalize_base_url(a,c))return nullptr;
    if(edit.protocol!=old_protocol||old_url!=sget(c,"base_url")||edit.model!=old_model){
        json_object_object_del(c,"context_window");
        json_object_object_del(c,"reported_context_window");
    }
    // A key never follows a configuration to a different server.
    const bool moved=existing&&(edit.protocol!=old_protocol||!same_endpoint(old_url.c_str(),sget(c,"base_url")));
    std::string key=edit.has_key?clean_secret_input(edit.api_key):std::string();
    if(key.empty()){
        if(existing&&!moved)key=sget(existing,"api_key");
        else if(preset&&*preset->key)key=preset->key;
        else if(existing&&*sget(existing,"api_key")){
            seterr(a,tr("服务商地址变了，请重新填写 API Key。"));
            return nullptr;
        }
    }
    put(c,"api_key",str(key.c_str()));
    put(c,"model",str(edit.model.c_str()));
    if(edit.reported_context_window>0&&edit.reported_context_window<=INT_MAX)
        put(c,"reported_context_window",json_object_new_int(static_cast<int>(edit.reported_context_window)));
    if(edit.has_effort){
        if(edit.reasoning_effort.empty())json_object_object_del(c,"reasoning_effort");
        else put(c,"reasoning_effort",str(edit.reasoning_effort.c_str()));
    }
    if(edit.context_window==0)json_object_object_del(c,"context_window");
    else if(edit.context_window>0){
        if(edit.context_window>INT_MAX){
            seterr(a,tr("请输入有效的窗口词元数。"));
            return nullptr;
        }
        put(c,"context_window",json_object_new_int(static_cast<int>(edit.context_window)));
    }
    if(config_valid(a,c))return nullptr;
    JsonPtr next(copy(a->store));
    J *list=get(next.get(),"profiles");
    std::string active=sget(next.get(),"active_profile");
    if(!edit.original.empty()&&edit.original!=edit.name){
        json_object_object_del(list,edit.original.c_str());
        if(active==edit.original)active=edit.name;
    }
    put(list,edit.name.c_str(),copy(c));
    if(edit.make_active||active.empty()||!get(list,active.c_str()))active=edit.name;
    put(next.get(),"active_profile",str(active.c_str()));
    status=500;
    if(write_store(a,next.get()))return nullptr;
    json_object_put(a->store);
    a->store=next.release();
    status=200;
    return owner.release();
}

int store_delete_profile(App *a,const char *name,int &status){
    status=500;
    if(store_load(a))return -1;
    if(!get(get(a->store,"profiles"),name)){
        status=404;
        seterr(a,tr("没有这个模型配置。"));
        return -1;
    }
    JsonPtr next(copy(a->store));
    J *list=get(next.get(),"profiles");
    json_object_object_del(list,name);
    if(!strcmp(sget(next.get(),"active_profile"),name)){
        // The first remaining model becomes the default, if any.
        std::string first;
        json_object_object_foreach(list,key,value){
            (void)value;
            first=key;
            break;
        }
        put(next.get(),"active_profile",str(first.c_str()));
    }
    if(write_store(a,next.get()))return -1;
    json_object_put(a->store);
    a->store=next.release();
    status=200;
    return 0;
}

int store_set_active(App *a,const char *name,int &status){
    status=500;
    if(store_load(a))return -1;
    if(!get(get(a->store,"profiles"),name)){
        status=404;
        seterr(a,tr("没有这个模型配置。"));
        return -1;
    }
    JsonPtr next(copy(a->store));
    put(next.get(),"active_profile",str(name));
    if(write_store(a,next.get()))return -1;
    json_object_put(a->store);
    a->store=next.release();
    status=200;
    return 0;
}
