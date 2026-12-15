#include "desk.hpp"
#include "tasks.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#ifdef _WIN32
#include "windows/win.hpp"
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace {
bool valid_id(std::string_view id){
    return id.size()==32&&std::all_of(id.begin(),id.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');});
}
std::string path(const App &app,std::string_view id,const char *suffix){
    return std::string(app.config_dir)+"/history/"+std::string(id)+suffix;
}
// json-c accepts a signed int input length, including the final NUL.
constexpr size_t history_limit=std::numeric_limits<int>::max()-1;
constexpr size_t metadata_limit=65536;
JsonPtr read(const std::string &file,size_t limit){
    size_t length=0;
    std::unique_ptr<char,decltype(&free)> bytes(read_bytes(file.c_str(),limit,&length),free);
    if(!bytes)return {};
    std::unique_ptr<json_tokener,decltype(&json_tokener_free)> tok(json_tokener_new(),json_tokener_free);
    if(!tok)return {};
    JsonPtr document(json_tokener_parse_ex(tok.get(),bytes.get(),static_cast<int>(length+1)));
    if(!document||!json_object_is_type(document.get(),json_type_object))return {};
    for(size_t i=json_tokener_get_parse_end(tok.get());i<length;++i){
        if(bytes.get()[i]=='\0'||!strchr(" \r\n\t",bytes.get()[i]))return {};
    }
    return document;
}
bool save(const App &app,const std::string &file,J *document,size_t limit){
    auto directory=std::string(app.config_dir)+"/history";
    if(mkdirs(directory.c_str(),0700))return false;
    size_t len=0;
    const char *data=json_object_to_json_string_length(document,JSON_C_TO_STRING_PLAIN,&len);
    return data&&len<=limit&&!atomic_file(file.c_str(),data,len,0600);
}
bool matching(const App &app,J *record){
    return !strcmp(sget(record,"profile"),sget(app.config,"profile"))
        &&!strcmp(sget(record,"model"),sget(app.config,"model"))
        &&!strcmp(sget(record,"protocol"),sget(app.config,"protocol"));
}
}
J *history_read(const App &app,const std::string &id){
    if(!valid_id(id))return nullptr;
    auto document=read(path(app,id,".data.json"),history_limit);
    return document.release();
}
J *history_context(const App &app,const std::string &id){
    JsonPtr document(history_read(app,id));
    J *context=get(document.get(),"context");
    if(!json_object_is_type(context,json_type_array))return arr();
    // Continued with another model, the conversation keeps its context too.
    return matching(app,document.get())?json_object_get(context):context_for_model(context);
}
namespace {
// Every saved conversation's metadata, with its id, newest first.
std::vector<JsonPtr> all_metadata(const App &app){
    std::vector<JsonPtr> records;
    std::error_code error;
    fs::directory_iterator iterator(fs_path(std::string(app.config_dir)+"/history"),error);
    if(error)return records;
    for(fs::directory_iterator end;iterator!=end;iterator.increment(error)){
        if(error)break;
        auto name=path_text(iterator->path().filename());
        if(name.size()!=42||!name.ends_with(".meta.json"))continue;
        auto id=name.substr(0,32);
        if(!valid_id(id))continue;
        auto record=read(path_text(iterator->path()),metadata_limit);
        if(!record||bget(record.get(),"deleted"))continue;
        put(record.get(),"id",str(id.c_str()));
        records.push_back(std::move(record));
    }
    std::sort(records.begin(),records.end(),[](const auto &left,const auto &right){
        return json_object_get_double(get(left.get(),"updated"))>json_object_get_double(get(right.get(),"updated"));
    });
    return records;
}
}
bool history_valid_id(std::string_view id){return valid_id(id);}
J *history_list(const App &app,const char *workspace){
    JsonPtr entries(arr());
    const char *wanted=workspace?workspace:app.root;
    for(auto &record:all_metadata(app))
        if(!strcmp(sget(record.get(),"workspace"),wanted))add(entries.get(),record.release());
    return entries.release();
}
namespace {
std::string lower_ascii(std::string_view text){
    std::string out(text);
    for(char &c:out)if(c>='A'&&c<='Z')c=static_cast<char>(c-'A'+'a');
    return out;
}
// One line around the match at `at`, cut between characters.
std::string snippet_around(const std::string &text,size_t at,size_t length){
    constexpr size_t before=48,after=120;
    size_t start=at>before?at-before:0,end=std::min(text.size(),at+length+after);
    const auto inside=[&](size_t i){return i<text.size()&&(static_cast<unsigned char>(text[i])&0xc0)==0x80;};
    while(start>0&&inside(start))start--;
    while(inside(end))end++;
    std::string out=start?"…":"";
    for(size_t i=start;i<end;i++){
        const char c=text[i];
        if(static_cast<unsigned char>(c)>=32)out+=c;
        else if(!out.empty()&&out.back()!=' ')out+=' ';
    }
    return out+(end<text.size()?"…":"");
}
}
J *history_search(const App &app,std::string_view query,size_t limit){
    J *hits=arr();
    const std::string wanted=lower_ascii(query);
    if(wanted.empty())return hits;
    // The files are large: look for the words as JSON writes them first, and
    // parse only the conversations that have them.
    JsonPtr quoted(str(wanted.c_str()));
    std::string needle=json_object_to_json_string_ext(quoted.get(),JSON_C_TO_STRING_PLAIN);
    needle=needle.substr(1,needle.size()-2);
    for(auto &record:all_metadata(app)){
        if(alen(hits)>=limit)break;
        const std::string id=sget(record.get(),"id");
        size_t size=0;
        std::unique_ptr<char,decltype(&free)> bytes(read_bytes(path(app,id,".data.json").c_str(),history_limit,&size),free);
        if(!bytes||lower_ascii({bytes.get(),size}).find(needle)==std::string::npos)continue;
        bytes.reset();
        JsonPtr document(history_read(app,id));
        J *messages=get(document.get(),"transcript");
        for(size_t i=0;i<alen(messages);i++){
            J *message=at(messages,i);
            const std::string_view role=sget(message,"role");
            std::string text;
            if(role=="user")text=*sget(message,"_member")?member_note_text(message):user_message_text(message);
            else if(role=="assistant")text=sget(message,"content");
            const size_t found=lower_ascii(text).find(wanted);
            if(found==std::string::npos)continue;
            J *hit=obj();
            put(hit,"id",str(id.c_str()));
            put(hit,"title",str(sget(record.get(),"title")));
            put(hit,"workspace",str(sget(record.get(),"workspace")));
            put(hit,"updated",json_object_new_double(json_object_get_double(get(record.get(),"updated"))));
            put(hit,"snippet",str(snippet_around(text,found,wanted.size()).c_str()));
            add(hits,hit);
            break;
        }
    }
    return hits;
}
J *history_meta(const App &app,const std::string &id){
    if(!valid_id(id))return nullptr;
    auto record=read(path(app,id,".meta.json"),metadata_limit);
    if(!record)return nullptr;
    put(record.get(),"id",str(id.c_str()));
    return record.release();
}
J *history_workspaces(const App &app){
    struct Workspace {size_t count=0;double updated=0;};
    std::map<std::string,Workspace> found;
    std::vector<std::string> order;
    for(auto &record:all_metadata(app)){
        const std::string workspace=sget(record.get(),"workspace");
        if(workspace.empty())continue;
        auto [entry,inserted]=found.try_emplace(workspace);
        if(inserted){order.push_back(workspace);entry->second.updated=json_object_get_double(get(record.get(),"updated"));}
        entry->second.count++;
    }
    J *list=arr();
    for(const auto &workspace:order){
        J *entry=obj();
        std::error_code error;
        put(entry,"workspace",str(workspace.c_str()));
        put(entry,"conversations",json_object_new_int64(static_cast<int64_t>(found[workspace].count)));
        put(entry,"updated",json_object_new_double(found[workspace].updated));
        put(entry,"exists",json_object_new_boolean(fs::is_directory(fs_path(workspace),error)));
        add(list,entry);
    }
    return list;
}

namespace {
std::string lock_path(const App &app,const std::string &id){return path(app,id,".lock");}
#ifdef _WIN32
// Readers must still see the holder record at the start of the file, so the
// lock covers one byte far past it.
OVERLAPPED lock_region(){OVERLAPPED region{};region.OffsetHigh=1;return region;}
#endif
}
long long current_process_id(){
#ifdef _WIN32
    return static_cast<long long>(GetCurrentProcessId());
#else
    return static_cast<long long>(getpid());
#endif
}
bool ConversationLock::acquire(const App &app,const std::string &id,const char *owner,long long controller,double wait_seconds){
    release();
    if(!valid_id(id))return false;
    if(mkdirs((std::string(app.config_dir)+"/history").c_str(),0700))return false;
    const std::string file=lock_path(app,id);
    // Without an owner the lock is only probed and the holder record kept.
    std::string text;
    if(owner){
        JsonPtr record(obj());
        put(record.get(),"owner",str(owner));
        put(record.get(),"pid",json_object_new_int64(current_process_id()));
        if(controller)put(record.get(),"controller",json_object_new_int64(controller));
        text=json_object_to_json_string_ext(record.get(),JSON_C_TO_STRING_PLAIN);
    }
    const double until=monotime()+wait_seconds;
#ifdef _WIN32
    HANDLE candidate=CreateFileW(fs_path(file).c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(candidate==INVALID_HANDLE_VALUE)return false;
    for(;;){
        OVERLAPPED region=lock_region();
        if(LockFileEx(candidate,LOCKFILE_EXCLUSIVE_LOCK|LOCKFILE_FAIL_IMMEDIATELY,0,1,0,&region))break;
        if(GetLastError()!=ERROR_LOCK_VIOLATION||monotime()>=until||interrupted){CloseHandle(candidate);return false;}
        Sleep(50);
    }
    if(owner){
        DWORD written=0;
        SetFilePointer(candidate,0,nullptr,FILE_BEGIN);
        SetEndOfFile(candidate);
        WriteFile(candidate,text.data(),static_cast<DWORD>(text.size()),&written,nullptr);
    }
    handle=reinterpret_cast<std::intptr_t>(candidate);
#else
    const int candidate=open(file.c_str(),O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
    if(candidate<0)return false;
    for(;;){
        if(!flock(candidate,LOCK_EX|LOCK_NB))break;
        if((errno!=EWOULDBLOCK&&errno!=EAGAIN&&errno!=EINTR)||monotime()>=until||interrupted){close(candidate);return false;}
        usleep(50000);
    }
    if(owner&&!ftruncate(candidate,0)){
        const ssize_t written=pwrite(candidate,text.data(),text.size(),0);
        (void)written;
    }
    handle=candidate;
#endif
    return true;
}
void ConversationLock::release(){
    if(handle<0)return;
#ifdef _WIN32
    HANDLE file=reinterpret_cast<HANDLE>(handle);
    OVERLAPPED region=lock_region();
    UnlockFileEx(file,0,1,0,&region);
    CloseHandle(file);
#else
    flock(static_cast<int>(handle),LOCK_UN);
    close(static_cast<int>(handle));
#endif
    handle=-1;
}
std::string conversation_user(const App &app,const std::string &id,long long controller){
    if(!valid_id(id))return {};
    {
        std::error_code error;
        if(!fs::exists(fs_path(lock_path(app,id)),error))return {};
    }
    ConversationLock probe;
    if(probe.acquire(app,id,nullptr))return {};
    size_t length=0;
    std::unique_ptr<char,decltype(&free)> bytes(read_bytes(lock_path(app,id).c_str(),4096,&length),free);
    JsonPtr record(bytes?json_tokener_parse(bytes.get()):nullptr);
    const std::string owner=sget(record.get(),"owner");
    if(owner=="terminal"&&controller&&json_object_get_int64(get(record.get(),"controller"))==controller)return {};
    if(owner=="serve"||owner=="terminal")return owner;
    return "unknown";
}
bool history_save(const App &app,const std::string &id,const std::string &title,J *config,bool deleted,const char *approval_mode){
    if(!valid_id(id))return false;
    if(mkdirs((std::string(app.config_dir)+"/history").c_str(),0700))return false;
    ResourceLock lock(app.config_dir);
    if(!lock.acquired())return false;
    JsonPtr metadata(obj());
    put(metadata.get(),"workspace",str(app.root));
    put(metadata.get(),"title",str(title.c_str()));
    put(metadata.get(),"profile",str(sget(config,"profile")));
    put(metadata.get(),"model",str(sget(config,"model")));
    put(metadata.get(),"deleted",json_object_new_boolean(deleted));
    if(!deleted&&approval_mode){
        put(metadata.get(),"approval_mode",str(approval_mode));
        put(metadata.get(),"reasoning_effort",str(sget(config,"reasoning_effort")));
    }
    if(deleted)for(auto key:{"title","profile","model"})json_object_object_del(metadata.get(),key);
    double now=std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    put(metadata.get(),"updated",json_object_new_double(now));
    if(!save(app,path(app,id,".meta.json"),metadata.get(),metadata_limit))return false;
    if(deleted){std::error_code error;fs::remove(fs_path(path(app,id,".data.json")),error);return !error;}
    return true;
}
// The members a conversation invited, kept with its record for resuming.
bool history_save_members(const App &app,const std::string &id,J *members){
    if(!valid_id(id))return false;
    ResourceLock lock(app.config_dir);
    if(!lock.acquired())return false;
    JsonPtr document(history_read(app,id));
    if(!document)document.reset(obj());
    put(document.get(),"members",copy(members));
    return save(app,path(app,id,".data.json"),document.get(),history_limit);
}
void history_checkpoint(App &app,size_t first){
    if(!valid_id(app.conversation_id))return;
    ResourceLock lock(app.config_dir);
    if(!lock.acquired())return;
    JsonPtr metadata=read(path(app,app.conversation_id,".meta.json"),metadata_limit);
    if(!metadata||bget(metadata.get(),"deleted"))return;
    JsonPtr document(history_read(app,app.conversation_id));
    if(!document){
        std::error_code error;
        if(fs::exists(fs_path(path(app,app.conversation_id,".data.json")),error)||error){
            fputs(tr("对话记录无法读取，已保留原文件。\n"),stderr);
            return;
        }
        document.reset(obj());
    }
    J *transcript=get(document.get(),"transcript");
    if(!json_object_is_type(transcript,json_type_array)){transcript=arr();put(document.get(),"transcript",transcript);}
    for(size_t i=first;i<alen(app.messages);i++)add(transcript,copy(at(app.messages,i)));
    put(document.get(),"context",json_object_get(app.messages));
    for(auto key:{"profile","model","protocol"})put(document.get(),key,str(sget(app.config,key)));
    if(!save(app,path(app,app.conversation_id,".data.json"),document.get(),history_limit))
        fputs(tr("无法保存对话记录，请检查本机配置目录。\n"),stderr);
}
// Cut the saved transcript and model context at the request of turn_id, so the
// conversation continues as if that request had never been sent.
bool history_rewind(App &app,const std::string &turn_id){
    if(!valid_id(app.conversation_id)||turn_id.empty())return false;
    ResourceLock lock(app.config_dir);
    if(!lock.acquired())return false;
    JsonPtr document(history_read(app,app.conversation_id));
    if(!document)return false;
    auto cut=[&](J *messages){
        for(size_t i=0;i<alen(messages);i++){
            J *message=at(messages,i);
            if(strcmp(sget(message,"role"),"user")||turn_id!=sget(message,"_turn"))continue;
            json_object_array_del_idx(messages,i,alen(messages)-i);
            return true;
        }
        return false;
    };
    J *context=get(document.get(),"context");
    if(!json_object_is_type(context,json_type_array)||!cut(context))return false;
    if(J *transcript=get(document.get(),"transcript");json_object_is_type(transcript,json_type_array))cut(transcript);
    if(!save(app,path(app,app.conversation_id,".data.json"),document.get(),history_limit))return false;
    json_object_put(app.messages);
    app.messages=copy(context);
    return true;
}
const char *conversation_busy_text(const std::string &user){
    if(user=="serve")return tr("该对话正在 DeskCode 桌面端或 desk serve 中使用，请先在那里关闭它。");
    if(user=="terminal")return tr("该对话正在另一个终端中使用，请先在那里退出该对话。");
    return tr("该对话正在其他地方使用，请稍后再试。");
}
std::string conversation_title(std::string_view source,bool automatic){
    if(!valid_utf8(source))return {};
    auto first=source.find_first_not_of(" \t\r\n");
    if(first==std::string_view::npos)return {};
    source.remove_prefix(first);
    if(automatic){
        for(std::string_view prefix:{"请帮我","能帮我","帮我","请你","Please ","please ","Can you ","Could you "})
            if(source.starts_with(prefix)&&source.size()>prefix.size()){source.remove_prefix(prefix.size());break;}
    }
    std::string title;bool gap=false;size_t count=0;
    while(!source.empty()){
        auto byte=static_cast<unsigned char>(source.front());
        if(automatic&&!title.empty()&&(byte=='\n'||byte=='\r'||byte=='?'||byte=='!'||source.starts_with("。")||source.starts_with("？")||source.starts_with("！")))break;
        if(byte<=32||byte==127){gap=!title.empty();source.remove_prefix(1);continue;}
        size_t width=byte<0x80?1:byte<0xe0?2:byte<0xf0?3:4;
        if(count+(gap?1:0)>=48){title+="…";break;}
        if(gap){title+=' ';count++;gap=false;}
        title.append(source.substr(0,width));source.remove_prefix(width);count++;
    }
    return title;
}
