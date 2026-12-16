#include "desk.hpp"
#include "tasks.hpp"
#include "mcp.hpp"
#include "ui.hpp"
#include "session_events.hpp"
#include <curl/curl.h>
#include <openssl/evp.h>
#include <condition_variable>
#include <mutex>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <arpa/inet.h>
#ifdef __APPLE__
#include <util.h>
#include <mach-o/dyld.h>
#include <sys/sysctl.h>
#else
#include <pty.h>
#endif
#include <termios.h>
#include <algorithm>
#include <functional>
#include <filesystem>
#include <thread>
#include <tuple>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
// Helper threads (fake servers, approvers) run CHECK too.
static std::atomic<int> checks{0};
static void cancel_command(int number){(void)number;interrupted=SIGINT;}
#define CHECK(x) do{checks++;if(!(x)){fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#x);exit(1);}}while(0)
static char sandbox[PATH_MAX];
static int sequence=0;
static App fresh(void){
    App a={
        .yes=true,.shell=true,.max_steps=8,.state="等待任务",.stream_text={}
    };
    char suffix[64];
    snprintf(suffix,sizeof suffix,"/case-%d",sequence++);
    CHECK(path_suffix(a.root,sandbox,suffix)==0);
    CHECK(mkdirs(a.root,0700)==0);
    char cfg[PATH_MAX];
    CHECK(path_suffix(cfg,a.root,"/config")==0);
    CHECK(setenv("XDG_CONFIG_HOME",cfg,1)==0);
    unsetenv("DESK_API_KEY");
    unsetenv("DESK_BASE_URL");
    unsetenv("DESK_MODEL");
    unsetenv("DESK_API_TYPE");
    CHECK(store_load(&a)==0);
    reset_session(&a);
    return a;
}
static J *config(const char *name,const char *protocol){
    J *c=config_default(name);
    put(c,"model",str("model-test"));
    put(c,"api_key",str("fake-test-key"));
    put(c,"protocol",str(protocol));
    put(c,"base_url",str(!strcmp(protocol,"anthropic")?"https://api.anthropic.com/v1":"https://example.com/v1"));
    return c;
}
static J *args(const char *path){
    J *v=obj();
    put(v,"path",str(path));
    return v;
}
static void test_utf8(void){
    CHECK(valid_utf8("中文 English 😀"));
    CHECK(valid_utf8(""));
    CHECK(!valid_utf8("\xc0\xaf"));
    CHECK(!valid_utf8("\xed\xa0\x80"));
    CHECK(!valid_utf8("\xf4\x90\x80\x80"));
    CHECK(!valid_utf8("\xe4\xb8"));
    CHECK(!valid_utf8("\x80"));
}
static void test_files(void){
    App a=fresh();
    J *v=args("你好.txt");
    put(v,"content",str("第一版"));
    put(v,"expected_sha256",NULL);
    J *r=tool_call(&a,"write_file",v);
    CHECK(!get(r,"error"));
    json_object_put(r);
    json_object_put(v);
    v=args("你好.txt");
    r=tool_call(&a,"read_file",v);
    CHECK(!strcmp(sget(r,"content"),"第一版"));
    char *digest=strdup(sget(r,"sha256"));
    json_object_put(r);
    json_object_put(v);
    v=args("你好.txt");
    put(v,"content",str("第二版"));
    put(v,"expected_sha256",str(digest));
    r=tool_call(&a,"write_file",v);
    CHECK(!get(r,"error"));
    char *backup=read_bytes(sget(r,"backup"),FILE_LIMIT,NULL);
    CHECK(backup&&!strcmp(backup,"第一版"));
    free(backup);
    json_object_put(r);
    r=tool_call(&a,"write_file",v);
    CHECK(get(r,"error"));
    json_object_put(r);
    json_object_put(v);
    free(digest);
    v=args("../outside");
    r=tool_call(&a,"read_file",v);
    CHECK(get(r,"error"));
    json_object_put(r);
    json_object_put(v);
    v=args(".env");
    r=tool_call(&a,"read_file",v);
    CHECK(get(r,"error"));
    json_object_put(r);
    json_object_put(v);
    // Protected names match without case: on macOS ".GIT" is the .git folder.
    for(const char *cased:{".GIT/hooks/pre-commit",".Env",".ENV.local",".SSH/id_ed25519",".Desk-Agent/hooks.json"}){
        v=args(cased);
        put(v,"content",str("#!/bin/sh\n"));
        put(v,"expected_sha256",nullptr);
        r=tool_call(&a,"write_file",v);
        CHECK(get(r,"error")&&strstr(sget(r,"error"),"Git"));
        json_object_put(r);
        json_object_put(v);
        char probe[PATH_MAX];
        CHECK(!path_suffix(probe,a.root,(std::string("/")+cased).c_str()));
        CHECK(access(probe,F_OK)!=0);
    }
    char link[PATH_MAX];
    CHECK(!path_suffix(link,a.root,"/escape"));
    CHECK(!symlink("/etc",link));
    v=args("escape/passwd");
    r=tool_call(&a,"read_file",v);
    CHECK(get(r,"error"));
    json_object_put(r);
    json_object_put(v);
    char *hash=sha256("abc",3);
    CHECK(!strcmp(hash,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    free(hash);
    // Sliced read_file: exact 1-based line range on normal and >256 KB files.
    {
        std::string multi="第一行\n第二行\n第三行\n第四行\n";
        char multi_path[PATH_MAX];
        CHECK(!path_suffix(multi_path,a.root,"/lines.txt"));
        CHECK(!atomic_file(multi_path,multi.data(),multi.size(),0600));
        char *multi_hash=sha256(multi.data(),multi.size());
        JsonPtr slice_args(args("lines.txt"));
        put(slice_args.get(),"start_line",json_object_new_int(2));
        put(slice_args.get(),"end_line",json_object_new_int(3));
        JsonPtr slice_res(tool_call(&a,"read_file",slice_args.get()));
        CHECK(!get(slice_res.get(),"error"));
        CHECK(bget(slice_res.get(),"sliced"));
        CHECK(iget(slice_res.get(),"start_line",0)==2);
        CHECK(iget(slice_res.get(),"end_line",0)==3);
        CHECK(iget(slice_res.get(),"total_lines",0)==4);
        CHECK(!strcmp(sget(slice_res.get(),"content"),"第二行\n第三行\n"));
        CHECK(!strcmp(sget(slice_res.get(),"sha256"),multi_hash));
        free(multi_hash);

        // Invalid range and wrong parameter types must be rejected.
        put(slice_args.get(),"start_line",json_object_new_int(0));
        slice_res.reset(tool_call(&a,"read_file",slice_args.get()));
        CHECK(get(slice_res.get(),"error"));
        put(slice_args.get(),"start_line",str("2"));
        slice_res.reset(tool_call(&a,"read_file",slice_args.get()));
        CHECK(get(slice_res.get(),"error"));

        // Files >256 KB fail full read_file, but succeed with a line slice.
        std::string huge;
        huge.reserve(320000);
        for(int i=1;i<=5000;i++)huge+="Line "+std::to_string(i)+": 0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ\n";
        CHECK(huge.size()>FILE_LIMIT);
        char huge_path[PATH_MAX];
        CHECK(!path_suffix(huge_path,a.root,"/huge.log"));
        CHECK(!atomic_file(huge_path,huge.data(),huge.size(),0600));
        JsonPtr full_req(args("huge.log")),full_res(tool_call(&a,"read_file",full_req.get()));
        CHECK(get(full_res.get(),"error"));
        JsonPtr huge_slice(args("huge.log"));
        put(huge_slice.get(),"start_line",json_object_new_int(4999));
        put(huge_slice.get(),"end_line",json_object_new_int(5000));
        JsonPtr huge_res(tool_call(&a,"read_file",huge_slice.get()));
        CHECK(!get(huge_res.get(),"error"));
        CHECK(iget(huge_res.get(),"total_lines",0)==5000);
        CHECK(strstr(sget(huge_res.get(),"content"),"Line 4999:")&&strstr(sget(huge_res.get(),"content"),"Line 5000:"));
        CHECK(strlen(sget(huge_res.get(),"sha256"))==64);
        JsonPtr huge_edit(args("huge.log"));
        put(huge_edit.get(),"old_text",str("Line 4999: 0123456789"));
        put(huge_edit.get(),"new_text",str("Line 4999 [EDITED]: 0123456789"));
        put(huge_edit.get(),"expected_sha256",str(sget(huge_res.get(),"sha256")));
        JsonPtr huge_edit_res(tool_call(&a,"edit_file",huge_edit.get()));
        CHECK(!get(huge_edit_res.get(),"error")&&bget(huge_edit_res.get(),"verified"));

        // Sorted list_files with file sizes and recursive max_depth.
        char sub_dir[PATH_MAX],sub_file[PATH_MAX];
        CHECK(!path_suffix(sub_dir,a.root,"/subdir"));
        CHECK(!mkdirs(sub_dir,0700));
        CHECK(!path_suffix(sub_file,a.root,"/subdir/nested.txt"));
        CHECK(!atomic_file(sub_file,"nested",6,0600));
        JsonPtr list_req(args("."));
        put(list_req.get(),"max_depth",json_object_new_int(2));
        JsonPtr list_res(tool_call(&a,"list_files",list_req.get()));
        CHECK(!get(list_res.get(),"error"));
        J *entries=get(list_res.get(),"entries");
        CHECK(alen(entries)>=3);
        CHECK(bget(at(entries,0),"directory")); // directories sorted first
        bool found_nested=false;
        for(size_t idx=0;idx<alen(entries);++idx){
            J *item=at(entries,idx);
            if(!strcmp(sget(item,"name"),"subdir/nested.txt")){
                found_nested=true;
                CHECK(iget(item,"size",0)==6);
            }
        }
        CHECK(found_nested);

        // Case-insensitive search_text and CRLF-tolerant edit_file + match_lines diagnostics.
        const char *crlf_doc="Header=Alpha\r\nSection=DeskCode\r\nFooter=Alpha\r\n";
        char crlf_path[PATH_MAX];
        CHECK(!path_suffix(crlf_path,a.root,"/crlf.txt"));
        CHECK(!atomic_file(crlf_path,crlf_doc,strlen(crlf_doc),0600));
        JsonPtr ci_search(args("crlf.txt"));
        put(ci_search.get(),"query",str("deskcode"));
        put(ci_search.get(),"case_insensitive",json_object_new_boolean(1));
        JsonPtr ci_res(tool_call(&a,"search_text",ci_search.get()));
        CHECK(alen(get(ci_res.get(),"matches"))==1&&iget(at(get(ci_res.get(),"matches"),0),"line",0)==2);

        char *crlf_hash=sha256(crlf_doc,strlen(crlf_doc));
        JsonPtr dup_edit(args("crlf.txt"));
        put(dup_edit.get(),"old_text",str("Alpha"));
        put(dup_edit.get(),"new_text",str("Beta"));
        put(dup_edit.get(),"expected_sha256",str(crlf_hash));
        JsonPtr dup_res(tool_call(&a,"edit_file",dup_edit.get()));
        CHECK(get(dup_res.get(),"error"));
        CHECK(iget(dup_res.get(),"match_count",0)==2);
        CHECK(alen(get(dup_res.get(),"match_lines"))==2);
        CHECK(json_object_get_int(at(get(dup_res.get(),"match_lines"),0))==1);
        CHECK(json_object_get_int(at(get(dup_res.get(),"match_lines"),1))==3);

        // LF old_text/new_text against CRLF file succeeds and preserves CRLF.
        JsonPtr lf_edit(args("crlf.txt"));
        put(lf_edit.get(),"old_text",str("Header=Alpha\nSection=DeskCode"));
        put(lf_edit.get(),"new_text",str("Header=Updated\nSection=DeskCode"));
        put(lf_edit.get(),"expected_sha256",str(crlf_hash));
        free(crlf_hash);
        JsonPtr lf_res(tool_call(&a,"edit_file",lf_edit.get()));
        CHECK(!get(lf_res.get(),"error")&&bget(lf_res.get(),"verified"));
        char *after_crlf=read_bytes(crlf_path,FILE_LIMIT,NULL);
        CHECK(after_crlf&&!strcmp(after_crlf,"Header=Updated\r\nSection=DeskCode\r\nFooter=Alpha\r\n"));
        free(after_crlf);
    }
    app_cleanup(&a);
}
static void fixture(App *a,const char *name,const void *data,size_t length){
    char path[PATH_MAX];
    CHECK(!path_suffix(path,a->root,name));
    CHECK(!atomic_file(path,data,length,0600));
}
static void test_search_and_edit(void){
    App a=fresh();
    const char *original="标题=旧值\r\n保留这一行\r\n";
    fixture(&a,"/文档.txt",original,strlen(original));
    fixture(&a,"/.env","旧值",strlen("旧值"));
    const char binary[]={ 'x', (char)0xff, '\n' };
    fixture(&a,"/binary",binary,sizeof binary);
    char ignored[PATH_MAX],link[PATH_MAX];
    CHECK(!path_suffix(ignored,a.root,"/node_modules"));
    CHECK(!mkdirs(ignored,0700));
    fixture(&a,"/node_modules/dependency","旧值",strlen("旧值"));
    CHECK(!path_suffix(link,a.root,"/alias.txt"));
    CHECK(!symlink("文档.txt",link));
    J *v=args(".");
    put(v,"query",str("旧值"));
    J *r=tool_call(&a,"search_text",v);
    CHECK(!get(r,"error"));
    CHECK(alen(get(r,"matches"))==1);
    CHECK(!strcmp(sget(at(get(r,"matches"),0),"path"),"文档.txt"));
    CHECK(iget(at(get(r,"matches"),0),"line",0)==1);
    CHECK(iget(r,"skipped",0)>=4);
    CHECK(!bget(r,"truncated"));
    json_object_put(r);
    put(v,"query",str(""));
    r=tool_call(&a,"search_text",v);
    CHECK(get(r,"error"));
    json_object_put(r);
    json_object_put(v);
    v=args("文档.txt");
    r=tool_call(&a,"read_file",v);
    char *hash=strdup(sget(r,"sha256"));
    json_object_put(r);
    put(v,"old_text",str("旧值"));
    put(v,"new_text",str("新值"));
    put(v,"expected_sha256",str(hash));
    r=tool_call(&a,"edit_file",v);
    CHECK(!get(r,"error")&&bget(r,"verified"));
    char *backup=read_bytes(sget(r,"backup"),FILE_LIMIT,NULL);
    CHECK(backup&&!strcmp(backup,original));
    free(backup);
    char path[PATH_MAX];
    CHECK(!path_suffix(path,a.root,"/文档.txt"));
    char *updated=read_bytes(path,FILE_LIMIT,NULL);
    CHECK(updated&&!strcmp(updated,"标题=新值\r\n保留这一行\r\n"));
    char *actual_hash=sha256(updated,strlen(updated));
    CHECK(!strcmp(sget(r,"sha256"),actual_hash));
    free(actual_hash);
    free(updated);
    json_object_put(r);
    struct stat st;
    CHECK(!stat(path,&st)&&(st.st_mode&0777)==0600);
    r=tool_call(&a,"edit_file",v);
    CHECK(get(r,"error"));
    json_object_put(r);
    put(v,"expected_sha256",NULL);
    r=tool_call(&a,"edit_file",v);
    CHECK(get(r,"error"));
    json_object_put(r);
    json_object_put(v);
    free(hash);
    fixture(&a,"/overlap.txt","aaa",3);
    v=args("overlap.txt");
    put(v,"old_text",str("aa"));
    put(v,"new_text",str("z"));
    hash=sha256("aaa",3);
    put(v,"expected_sha256",str(hash));
    r=tool_call(&a,"edit_file",v);
    CHECK(get(r,"error"));
    json_object_put(r);
    put(v,"old_text",str("aaa"));
    put(v,"new_text",str(""));
    r=tool_call(&a,"edit_file",v);
    CHECK(!get(r,"error"));
    json_object_put(r);
    json_object_put(v);
    free(hash);
    CHECK(!path_suffix(path,a.root,"/overlap.txt"));
    size_t n=99;
    updated=read_bytes(path,FILE_LIMIT,&n);
    CHECK(updated&&n==0);
    free(updated);
    char many[4096]="";
    for(int i=0;i<200;i++)strcat(many,"匹配\n");
    fixture(&a,"/many.txt",many,strlen(many));
    v=args("many.txt");
    put(v,"query",str("匹配"));
    r=tool_call(&a,"search_text",v);
    CHECK(alen(get(r,"matches"))==120&&bget(r,"truncated"));
    CHECK(iget(at(get(r,"matches"),119),"line",0)==120);
    json_object_put(r);
    json_object_put(v);
    // Line numbers survive skipped lines, blank lines, a repeat on one line and
    // a final line without a newline.
    const char sparse[]="无关\n\n命中 一\n无关\n\n\n命中 命中 二\n无关\n末行命中";
    fixture(&a,"/sparse.txt",sparse,strlen(sparse));
    v=args("sparse.txt");
    put(v,"query",str("命中"));
    r=tool_call(&a,"search_text",v);
    CHECK(alen(get(r,"matches"))==3&&!bget(r,"truncated"));
    CHECK(iget(at(get(r,"matches"),0),"line",0)==3);
    CHECK(!strcmp(sget(at(get(r,"matches"),0),"text"),"命中 一"));
    CHECK(iget(at(get(r,"matches"),1),"line",0)==7);
    CHECK(!strcmp(sget(at(get(r,"matches"),1),"text"),"命中 命中 二"));
    CHECK(iget(at(get(r,"matches"),2),"line",0)==9);
    CHECK(!strcmp(sget(at(get(r,"matches"),2),"text"),"末行命中"));
    json_object_put(r);
    json_object_put(v);
    app_cleanup(&a);
}
static void test_config(void){
    App a=fresh();
    J *one=config("日常助手","openai"),*two=config("备用","anthropic");
    CHECK(!save_config(&a,one));
    put(two,"api_key",str("different-native-key"));
    put(two,"max_tokens",json_object_new_int(8192));
    CHECK(!save_config(&a,two));
    CHECK(!strcmp(sget(a.config,"profile"),"备用"));
    CHECK(!activate(&a,"日常助手"));
    CHECK(!strcmp(sget(a.config,"protocol"),"openai"));
    CHECK(!strcmp(sget(a.config,"api_key"),"fake-test-key"));
    J *kept=obj();put(kept,"role",str("user"));put(kept,"content",str("keep this context"));add(a.messages,kept);
    const auto revision=a.session_revision;
    CHECK(!activate(&a,"日常助手"));CHECK(a.session_revision==revision);CHECK(alen(a.messages)==1);
    char path[PATH_MAX];
    CHECK(!path_suffix(path,a.config_dir,"/settings.json"));
    struct stat st;
    CHECK(!stat(path,&st));
    CHECK((st.st_mode&0777)==0600);
    J *arguments=args(path),*result=tool_call(&a,"read_file",arguments);
    CHECK(get(result,"error"));
    json_object_put(result);
    json_object_put(arguments);
    J *bad=copy(two);
    put(bad,"base_url",str("http://remote.example/v1"));
    CHECK(config_valid(&a,bad)!=0);
    put(bad,"base_url",str("https://user:password@example.com/v1"));
    CHECK(config_valid(&a,bad)!=0);
    json_object_put(bad);
    App b={};
    CHECK(!store_load(&b));
    CHECK(!strcmp(sget(b.config,"profile"),"日常助手"));
    CHECK(iget(get(get(b.store,"profiles"),"备用"),"max_tokens",0)==8192);
    app_cleanup(&b);
    json_object_put(one);
    json_object_put(two);
    app_cleanup(&a);
}
static void test_migration(void){
    App a=fresh();
    char toml[PATH_MAX],auth[PATH_MAX];
    CHECK(!mkdirs(a.config_dir,0700));
    CHECK(!path_suffix(toml,a.config_dir,"/config.toml"));
    CHECK(!path_suffix(auth,a.config_dir,"/auth.json"));
    const char *text="active_profile = \"claude\"\n\n[profiles.\"claude\"]\nbase_url = \"https://api.anthropic.com/v1\"\nmodel = \"claude-test\"\nprotocol = \"anthropic\"\nmax_tokens = 8192\nanthropic_version = \"2023-06-01\"\n";
    CHECK(!atomic_file(toml,text,strlen(text),0600));
    const char *keys="{\"profiles\":{\"claude\":\"legacy-secret\"}}";
    CHECK(!atomic_file(auth,keys,strlen(keys),0600));
    App b={};
    CHECK(!store_load(&b));
    CHECK(!strcmp(sget(b.config,"api_key"),"legacy-secret"));
    CHECK(iget(b.config,"max_tokens",0)==8192);
    CHECK(!strcmp(sget(b.config,"protocol"),"anthropic"));
    CHECK(!save_config(&b,b.config));
    char *unchanged=read_bytes(toml,262144,NULL);
    CHECK(unchanged&&!strcmp(unchanged,text));
    free(unchanged);
    app_cleanup(&a);
    app_cleanup(&b);
}
static bool alive(pid_t pid){
#ifdef __APPLE__
    int mib[4]={CTL_KERN,KERN_PROC,KERN_PROC_PID,static_cast<int>(pid)};
    struct kinfo_proc info{};
    size_t len=sizeof info;
    if(sysctl(mib,4,&info,&len,nullptr,0)<0||len==0)return false;
    return info.kp_proc.p_stat!=SZOMB;
#else
    char path[64];
    snprintf(path,sizeof path,"/proc/%ld/stat",(long)pid);
    FILE *f=fopen(path,"r");
    if(!f)return false;
    char line[2048];
    char *result=fgets(line,sizeof line,f);
    fclose(f);
    if(!result)return false;
    char *p=strrchr(line,')');
    return p&&p[2]!='Z'&&p[2]!='X';
#endif
}
static void test_process(void){
    App a=fresh();
    J *r=run_command(&a,"printf '你好'; printf ' error' >&2; exit 7",2000);
    CHECK(iget(r,"exit_code",0)==7);
    CHECK(!strcmp(sget(r,"output"),"你好 error"));
    json_object_put(r);
    setenv("DESK_API_KEY","dont-echo-this",1);
    r=run_command(&a,"printf '%s' \"${DESK_API_KEY-unset}\"",2000);
    CHECK(!strcmp(sget(r,"output"),"unset"));
    json_object_put(r);
    unsetenv("DESK_API_KEY");
    r=run_command(&a,"head -c 3000000 /dev/zero > large.bin && head -c 3000000 large.bin",5000);
    CHECK(iget(r,"exit_code",-1)==0);
    CHECK(!bget(r,"timed_out"));
    CHECK(!bget(r,"truncated"));
    CHECK(json_object_get_string_len(get(r,"output"))==3000000);
    json_object_put(r);
    r=run_command(&a,"head -c 9000000 /dev/zero",5000);
    CHECK(iget(r,"exit_code",-1)==0);
    CHECK(bget(r,"truncated"));
    CHECK(json_object_get_string_len(get(r,"output"))==COMMAND_OUTPUT_LIMIT);
    json_object_put(r);
    r=run_command(&a,"sleep 10 & echo $! > child.pid; wait",50);
    CHECK(bget(r,"timed_out"));
    CHECK(iget(r,"exit_code",0)<0);
    json_object_put(r);
    char path[PATH_MAX];
    CHECK(!path_suffix(path,a.root,"/child.pid"));
    char *pid_text=read_bytes(path,100,NULL);
    CHECK(pid_text);
    pid_t pid=(pid_t)strtol(pid_text,NULL,10);
    free(pid_text);
    double until=monotime()+2;
    while(alive(pid)&&monotime()<until)usleep(1000);
    CHECK(!alive(pid));
    struct sigaction action{},previous;
    action.sa_handler=cancel_command;
    sigemptyset(&action.sa_mask);
    CHECK(!sigaction(SIGALRM,&action,&previous));
    alarm(1);
    r=run_command(&a,"sleep 30",30000);
    alarm(0);
    CHECK(interrupted==SIGINT);
    CHECK(get(r,"error"));
    json_object_put(r);
    interrupted=0;
    CHECK(!sigaction(SIGALRM,&previous,NULL));
    app_cleanup(&a);
}
static void test_context_and_validation(void){
    App a=fresh();
    CHECK(model_context_window(a.config)==200000);
    J *large=obj();
    put(large,"role",str("user"));
    put(large,"content",str(std::string(250000,'a').c_str()));
    add(a.messages,large);
    JsonPtr fitted(context(&a,nullptr));
    CHECK(fitted&&json_object_get_string_len(get(at(fitted.get(),0),"content"))==250000);
    put(large,"content",str(std::string(1500000,'a').c_str()));
    put(a.config,"reported_context_window",json_object_new_int(1000000));
    fitted.reset(context(&a,nullptr));
    CHECK(fitted&&json_object_get_string_len(get(at(fitted.get(),0),"content"))==1500000);
    put(a.config,"context_window",json_object_new_int(70000));
    CHECK(model_context_window(a.config)==70000);
    fitted.reset(context(&a,nullptr));
    CHECK(!fitted);
    {
        // A measured byte-per-token ratio widens the budget for text that
        // tokenizes densely; tiny reports and a model switch leave the default.
        put(large,"content",str(std::string(200000,'a').c_str()));
        fitted.reset(context(&a,nullptr));
        CHECK(!fitted);
        observe_prompt_tokens(a,40000,100);
        CHECK(a.context_bytes_per_token==0);
        observe_prompt_tokens(a,400000,100000);
        CHECK(a.context_bytes_per_token==4.0);
        fitted.reset(context(&a,nullptr));
        CHECK(fitted&&json_object_get_string_len(get(at(fitted.get(),0),"content"))==200000);
        const std::string model=sget(a.config,"model");
        put(a.config,"model",str("another-model"));
        fitted.reset(context(&a,nullptr));
        CHECK(!fitted);
        put(a.config,"model",str(model.c_str()));
        a.context_bytes_per_token=0;
        a.context_model.clear();
        JsonPtr deepseek(obj());
        put(deepseek.get(),"base_url",str("https://api.deepseek.com/v1"));
        put(deepseek.get(),"model",str("deepseek-v4-pro"));
        CHECK(model_context_window(deepseek.get())==1048576);
        put(deepseek.get(),"base_url",str("https://api.deepseek.company"));
        CHECK(model_context_window(deepseek.get())==200000);
    }
    {
        // A window too small for the tool definitions says so instead of
        // asking for a shorter request.
        JsonPtr tools(schemas(&a));
        put(a.config,"context_window",json_object_new_int(8000));
        put(large,"content",str("hi"));
        a.error[0]=0;
        fitted.reset(context(&a,tools.get()));
        CHECK(!fitted&&strstr(a.error,"8000"));
        put(a.config,"context_window",json_object_new_int(70000));
        a.error[0]=0;
        fitted.reset(context(&a,tools.get()));
        CHECK(fitted&&!a.error[0]);
    }
    reset_session(&a);
    for(int i=0;i<10;i++){
        J *m=obj();
        put(m,"role",str("user"));
        put(m,"content",str("old"));
        add(a.messages,m);
        m=obj();
        put(m,"role",str("assistant"));
        put(m,"content",str("done"));
        add(a.messages,m);
    }
    J *m=obj();
    put(m,"role",str("user"));
    put(m,"content",str("current"));
    add(a.messages,m);
    J *defs=schemas(&a),*ctx=context(&a,defs);
    CHECK(ctx);
    CHECK(alen(ctx)==21);
    CHECK(alen(a.messages)==21);
    CHECK(!strcmp(sget(at(ctx,alen(ctx)-1),"content"),"current"));
    json_object_put(ctx);
    J *call_reply=json_tokener_parse(R"({"role":"assistant","tool_calls":[{"id":"shot","type":"function","function":{"name":"mcp_screenshot","arguments":"{}"}}]})");
    add(a.messages,call_reply);
    J *shot=obj();
    put(shot,"role",str("tool"));
    put(shot,"tool_call_id",str("shot"));
    {
        // write_file accepts FILE_LIMIT bytes; its escaped arguments must parse.
        std::string body;
        while(body.size()<FILE_LIMIT-64)body+="line \"quoted\"\t值\n";
        JsonPtr payload(obj());
        put(payload.get(),"path",str("big.txt"));
        put(payload.get(),"content",str(body.c_str()));
        const char *wire=json_object_to_json_string_ext(payload.get(),JSON_C_TO_STRING_PLAIN);
        CHECK(strlen(wire)>FILE_LIMIT);
        JsonPtr parsed(parse_tool_arguments(wire));
        CHECK(parsed&&strlen(sget(parsed.get(),"content"))==body.size());
        CHECK(!parse_tool_arguments(std::string(TOOL_ARGUMENTS_LIMIT+1,' ').c_str()));
    }
    const std::string oversized=R"({"content":[{"type":"image","data":")"+std::string(256000,'A')+
        R"("},{"type":"text","text":"Desktop tree still available"},{"type":"text","text":")"+
        std::string(256000,'x')+R"("}]})";
    put(shot,"content",str(oversized.c_str()));
    add(a.messages,shot);
    bool compacted=false;
    JsonPtr compact(context(&a,defs,&compacted));
    CHECK(compact&&compacted);
    CHECK(alen(compact.get())==5);
    CHECK(!strcmp(sget(at(compact.get(),2),"content"),"current"));
    CHECK(!strcmp(sget(at(compact.get(),4),"tool_call_id"),"shot"));
    CHECK(strstr(sget(at(compact.get(),4),"content"),"Desktop tree still available"));
    CHECK(strstr(sget(at(compact.get(),4),"content"),"smaller screenshot"));
    CHECK(!strstr(sget(at(compact.get(),4),"content"),"AAAAAAAA"));
    CHECK(strlen(sget(shot,"content"))==oversized.size());
    J *followup=obj();
    put(followup,"role",str("user"));
    put(followup,"content",str("continue"));
    add(a.messages,followup);
    compact.reset(context(&a,defs,&compacted));
    CHECK(compact&&!compacted);
    const size_t followup_size=alen(compact.get());
    CHECK(followup_size==24);
    CHECK(!strcmp(sget(at(compact.get(),followup_size-2),"tool_call_id"),"shot"));
    CHECK(strstr(sget(at(compact.get(),followup_size-2),"content"),"Desktop tree still available"));
    CHECK(!json_object_array_del_idx(a.messages,alen(a.messages)-1,1));
    for(int i=0;i<20;++i){
        const std::string id="extra-"+std::to_string(i);
        J *reply=copy(call_reply),*tool=copy(shot);
        put(at(get(reply,"tool_calls"),0),"id",str(id.c_str()));
        put(tool,"tool_call_id",str(id.c_str()));
        const std::string result=R"({"output":")"+std::string(8000,'x')+R"("})";
        put(tool,"content",str(result.c_str()));
        add(a.messages,reply);
        add(a.messages,tool);
    }
    compact.reset(context(&a,defs,&compacted));
    CHECK(compact&&compacted);
    CHECK(strstr(sget(at(compact.get(),1),"content"),"Automatic context summary"));
    CHECK(!strcmp(sget(at(compact.get(),2),"content"),"current"));
    CHECK(alen(compact.get())<43);
    CHECK(!strcmp(sget(at(compact.get(),alen(compact.get())-1),"tool_call_id"),"extra-19"));
    for(size_t i=3;i<alen(compact.get());i+=2){
        CHECK(!strcmp(sget(at(get(at(compact.get(),i),"tool_calls"),0),"id"),
            sget(at(compact.get(),i+1),"tool_call_id")));
    }
    json_object_put(defs);
    J *data=json_tokener_parse("{\"stop_reason\":\"max_tokens\",\"content\":[{\"type\":\"tool_use\",\"id\":\"x\",\"name\":\"write_file\",\"input\":{}}]}");
    CHECK(!native_response(&a,data));
    json_object_put(data);
    data=json_tokener_parse("{\"stop_reason\":\"tool_use\",\"content\":[{\"type\":\"tool_use\",\"id\":\"x\",\"name\":\"read_file\",\"input\":\"bad\"}]}");
    CHECK(!native_response(&a,data));
    json_object_put(data);
    app_cleanup(&a);
}
static void test_tool_configuration(){
    App a=fresh();a.shell=true;a.desktop=true;
    JsonPtr enabled(schemas(&a));CHECK(alen(enabled.get())==20);
    // Mutating one caller's schema must not change validation or other callers.
    json_object_object_del(get(get(get(at(enabled.get(),0),"function"),"parameters"),"properties"),"path");
    JsonPtr untouched(schemas(&a));
    CHECK(get(get(get(get(at(untouched.get(),0),"function"),"parameters"),"properties"),"path"));
    JsonPtr empty(obj()),result(tool_call(&a,"list_files",empty.get()));CHECK(tool_failed(result.get()));
    a.shell=false;a.desktop=false;
    JsonPtr disabled(schemas(&a));CHECK(alen(disabled.get())==13);
    JsonPtr shell_args(obj());put(shell_args.get(),"command",str("exit 0"));
    result.reset(tool_call(&a,"run_shell",shell_args.get()));CHECK(tool_failed(result.get()));
    JsonPtr desktop_args(obj());put(desktop_args.get(),"app",str(""));
    result.reset(tool_call(&a,"desktop_snapshot",desktop_args.get()));CHECK(tool_failed(result.get()));
    a.shell=true;enabled.reset(schemas(&a));CHECK(alen(enabled.get())==16);
    a.shell=false;enabled.reset(schemas(&a));CHECK(alen(enabled.get())==13);
    a.subagent=true;enabled.reset(schemas(&a));CHECK(alen(enabled.get())==4);
    JsonPtr research_args(obj());put(research_args.get(),"question",str("nested?"));
    result.reset(tool_call(&a,"delegate_research",research_args.get()));CHECK(tool_failed(result.get()));
    JsonPtr task_args(obj());put(task_args.get(),"prompt",str("nested task"));
    result.reset(tool_call(&a,"delegate_task",task_args.get()));CHECK(tool_failed(result.get()));
    a.subagent=false;
    app_cleanup(&a);
}
/* A local HTTP server; no external model or real credential. */ static pid_t fake_server(App *a,const char **responses,int count,int http_status=200,int delay_ms=0,bool keep_alive=false,bool truncate_response=false){
    int fd=socket(AF_INET,SOCK_STREAM,0);
    CHECK(fd>=0);
    struct sockaddr_in address{};
    address.sin_family=AF_INET;
    address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    CHECK(!bind(fd,(struct sockaddr *)&address,sizeof address));
    socklen_t length=sizeof address;
    CHECK(!getsockname(fd,(struct sockaddr *)&address,&length));
    CHECK(!listen(fd,4));
    char base[128];
    snprintf(base,sizeof base,"http://127.0.0.1:%d/v1",ntohs(address.sin_port));
    put(a->config,"base_url",str(base));
    pid_t child=fork();
    CHECK(child>=0);
    if(!child){
        alarm(12);
        FILE *stream=nullptr;
        for(int i=0;i<count;i++){
            if(!stream){
                int client=accept(fd,NULL,NULL);
                if(client<0)_exit(2);
                stream=fdopen(client,"r+");
                if(!stream)_exit(2);
            }
            char *line=NULL;
            size_t cap=0;
            long content_length=0;
            char request_path[1024]="",method[16]="";
            J *capture=obj();
            if(getline(&line,&cap,stream)<0)_exit(2);
            sscanf(line,"%15s %1023s",method,request_path);
            put(capture,"path",str(request_path));put(capture,"method",str(method));
            while(getline(&line,&cap,stream)>0&&strcmp(line,"\r\n")){
                if(!strncasecmp(line,"Content-Length:",15))content_length=strtol(line+15,NULL,10);
                if(!strncasecmp(line,"Authorization:",14))put(capture,"authorization",str(line));
                if(!strncasecmp(line,"x-api-key:",10))put(capture,"key",str(line));
                if(!strncasecmp(line,"anthropic-version:",18))put(capture,"version",str(line));
                if(!strncasecmp(line,"Expect:",7))put(capture,"expect",str(line));
            }
            free(line);
            if(content_length<0||content_length>4000000)_exit(2);
            std::string body(static_cast<size_t>(content_length),'\0');
            if(content_length&&fread(body.data(),1,body.size(),stream)!=body.size())_exit(2);
            J *parsed=json_tokener_parse(body.c_str());
            put(capture,"body",parsed);
            char path[PATH_MAX],suffix[64];
            snprintf(suffix,sizeof suffix,"/request-%d.json",i);
            if(path_suffix(path,a->root,suffix))_exit(2);
            const char *data=json_object_to_json_string(capture);
            if(atomic_file(path,data,strlen(data),0600))_exit(2);
            json_object_put(capture);
            if(delay_ms)usleep(static_cast<useconds_t>(delay_ms)*1000);
            bool reuse=keep_alive&&i+1<count;
            const char *content_type=std::string_view(responses[i]).starts_with("data:")?"text/event-stream":"application/json";
            fprintf(stream,"HTTP/1.1 %d Test\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: %s\r\n\r\n%s",
                    http_status,content_type,strlen(responses[i])+(truncate_response?100:0),reuse?"keep-alive":"close",responses[i]);
            fflush(stream);
            if(!reuse){fclose(stream);stream=nullptr;}
        }
        close(fd);
        _exit(0);
    }
    close(fd);
    return child;
}
static J *capture(App *a,int i){
    char path[PATH_MAX],suffix[64];
    snprintf(suffix,sizeof suffix,"/request-%d.json",i);
    CHECK(!path_suffix(path,a->root,suffix));
    char *text=read_bytes(path,4500000,NULL);
    CHECK(text);
    J *j=json_tokener_parse(text);
    free(text);
    CHECK(j);
    return j;
}
static void server_done(pid_t child){
    int status=0;
    pid_t ended=0;
    double until=monotime()+15;
    while(monotime()<until&&(ended=waitpid(child,&status,WNOHANG))==0)usleep(5000);
    if(ended!=child){
        fprintf(stderr,"server_done timeout waiting for fake_server pid %ld\n",static_cast<long>(child));
        kill(child,SIGKILL);
        waitpid(child,&status,0);
    }
    CHECK(ended==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
}
static void test_http_reuse(){
    App a=fresh();json_object_put(a.config);a.config=config("reuse","openai");
    const char *responses[]={"{\"ok\":true}","{\"ok\":true}","{\"ok\":true}","{\"ok\":true}"};
    // The fixture accepts one TCP connection for all four requests.
    pid_t server=fake_server(&a,responses,4,200,0,true);
    JsonPtr payload(obj());put(payload.get(),"request",str("first"));
    JsonPtr result(api_request(&a,a.config,"/chat/completions",payload.get()));CHECK(bget(result.get(),"ok"));
    put(a.config,"protocol",str("anthropic"));put(a.config,"api_key",str("native-test-key"));
    put(a.config,"anthropic_version",str("2023-06-01"));put(a.config,"max_tokens",json_object_new_int(4096));
    put(payload.get(),"request",str("second"));
    result.reset(api_request(&a,a.config,"/messages",payload.get()));CHECK(bget(result.get(),"ok"));
    result.reset(api_request(&a,a.config,"/models",nullptr));CHECK(bget(result.get(),"ok"));
    put(a.config,"protocol",str("openai"));put(a.config,"api_key",str("changed-test-key"));
    result.reset(api_request(&a,a.config,"/models",nullptr));CHECK(bget(result.get(),"ok"));
    server_done(server);
    for(int i=0;i<4;i++){
        JsonPtr request(capture(&a,i));bool native=i==1||i==2;
        CHECK(!strcmp(sget(request.get(),"method"),i<2?"POST":"GET"));
        CHECK((get(request.get(),"body")!=nullptr)==(i<2));
        CHECK((get(request.get(),"authorization")!=nullptr)==!native);
        CHECK((get(request.get(),"key")!=nullptr)==native);
        CHECK((get(request.get(),"version")!=nullptr)==native);
        if(i==0)CHECK(strstr(sget(request.get(),"authorization"),"fake-test-key"));
        if(native)CHECK(strstr(sget(request.get(),"key"),"native-test-key"));
        if(i==3)CHECK(strstr(sget(request.get(),"authorization"),"changed-test-key"));
        if(i<2)CHECK(!strcmp(sget(get(request.get(),"body"),"request"),i?"second":"first"));
    }
    app_cleanup(&a);
}
static J *model_call(const char *id,const char *name,J *arguments){
    JsonPtr input(arguments);
    J *call=obj(),*fn=obj();
    put(call,"id",str(id));
    put(call,"type",str("function"));
    put(fn,"name",str(name));
    put(fn,"arguments",str(json_object_to_json_string_ext(input.get(),JSON_C_TO_STRING_PLAIN)));
    put(call,"function",fn);
    return call;
}
static std::string model_reply(J *calls,const char *text=""){
    JsonPtr response(obj());
    J *choices=arr(),*choice=obj(),*message=obj();
    put(message,"role",str("assistant"));
    put(message,"content",str(text));
    if(calls)put(message,"tool_calls",calls);
    put(choice,"message",message);
    add(choices,choice);
    put(response.get(),"choices",choices);
    return json_object_to_json_string_ext(response.get(),JSON_C_TO_STRING_PLAIN);
}
static std::string model_tool(const char *id,const char *name,J *arguments){
    J *calls=arr();
    add(calls,model_call(id,name,arguments));
    return model_reply(calls);
}
static J *command(const char *text){
    J *v=obj();
    put(v,"command",str(text));
    return v;
}
static int workflow(App *a,const std::vector<std::string> &replies){
    std::vector<const char *> responses;
    for(const auto &reply:replies)responses.push_back(reply.c_str());
    json_object_put(a->config);
    a->config=config("test","openai");
    pid_t child=fake_server(a,responses.data(),static_cast<int>(responses.size()));
    int result=run_task(a,"完成任务并检查实际结果");
    if(result)fprintf(stderr,"Workflow stopped: %s\n",a->error);
    server_done(child);
    return result;
}
static void test_edit_workflow(void){
    App a=fresh();
    const char *original="欢迎：旧内容\n保留这行\n";
    fixture(&a,"/welcome.txt",original,strlen(original));
    char *hash=sha256(original,strlen(original));
    J *search=args(".");
    put(search,"query",str("旧内容"));
    J *edit=args("welcome.txt");
    put(edit,"old_text",str("旧内容"));
    put(edit,"new_text",str("新的欢迎语 😀"));
    put(edit,"expected_sha256",str(hash));
    free(hash);
    CHECK(!workflow(&a,{
        model_tool("find","search_text",search),
        model_tool("read","read_file",args("welcome.txt")),
        model_tool("edit","edit_file",edit),
        model_tool("check","read_file",args("welcome.txt")),
        model_reply(nullptr,"已修改并读取核对。")
    }));
    JsonPtr request(capture(&a,4));
    J *messages=get(get(request.get(),"body"),"messages");
    const char *result=sget(at(messages,alen(messages)-1),"content");
    CHECK(strstr(result,"新的欢迎语 😀")&&strstr(result,"保留这行"));
    request.reset(capture(&a,3));
    messages=get(get(request.get(),"body"),"messages");
    JsonPtr written(json_tokener_parse(sget(at(messages,alen(messages)-1),"content")));
    CHECK(bget(written.get(),"verified"));
    CHECK(*sget(written.get(),"backup"));
    app_cleanup(&a);
}
static void test_recovery_and_loops(void){
    App a=fresh();
    CHECK(workflow(&a,{
        model_tool("bad","run_shell",command("exit 7")),
        model_tool("unrelated","list_files",args(".")),
        model_tool("unrelated-shell","run_shell",command("pwd")),
        model_reply(nullptr,"False success")
    })!=0);
    CHECK(!strcmp(a.state,"失败"));
    CHECK(!strstr(json_object_to_json_string(a.messages),"False success"));
    app_cleanup(&a);
    a=fresh();
    CHECK(workflow(&a,{
        model_tool("first","run_shell",command("test -f a")),
        model_tool("second","run_shell",command("test -f b")),
        model_tool("fix-one","run_shell",command("touch a")),
        model_tool("verify-one","run_shell",command("test -f a")),
        model_reply(nullptr,"False success")
    })!=0);
    CHECK(strstr(a.error,"未恢复"));
    app_cleanup(&a);
    a=fresh();
    J *write=args("ready.txt");
    put(write,"content",str("ready"));
    put(write,"expected_sha256",nullptr);
    J *retry=arr();
    add(retry,model_call("retry1","run_shell",command("test -f ready.txt")));
    add(retry,model_call("retry2","run_shell",command("test -r ready.txt")));
    add(retry,model_call("retry3","run_shell",command("test -s ready.txt")));
    CHECK(!workflow(&a,{
        model_tool("missing","run_shell",command("test -f ready.txt")),
        model_tool("missing2","run_shell",command("test -r ready.txt")),
        model_tool("missing3","run_shell",command("test -s ready.txt")),
        model_tool("create","write_file",write),
        model_reply(retry),
        model_reply(nullptr,"已创建并核对。")
    }));
    CHECK(!strcmp(a.state,"本轮结束"));
    app_cleanup(&a);
    a=fresh();
    fixture(&a,"/stable.txt","stable",6);
    write=args("after-repeat.txt");
    put(write,"content",str("executed"));
    put(write,"expected_sha256",nullptr);
    J *last=arr();
    add(last,model_call("read3","read_file",args("stable.txt")));
    add(last,model_call("read4","read_file",args("stable.txt")));
    add(last,model_call("write-after-repeat","write_file",write));
    a.on_tool_start=[&](const char *id,const char *,J *){
        if(!strcmp(id,"read4"))fixture(&a,"/stable.txt","new from another session",24);
    };
    CHECK(!workflow(&a,{
        model_tool("read1","read_file",args("stable.txt")),
        model_tool("read2","read_file",args("stable.txt")),
        model_reply(last),
        model_reply(nullptr,"已改用其他操作。")
    }));
    CHECK(strstr(sget(at(a.messages,alen(a.messages)-4),"content"),"recovery_hint"));
    JsonPtr fresh_read(json_tokener_parse(sget(at(a.messages,alen(a.messages)-3),"content")));
    CHECK(!strcmp(sget(fresh_read.get(),"content"),"new from another session"));
    CHECK(!get(fresh_read.get(),"recovery_hint"));
    char path[PATH_MAX];
    CHECK(!path_suffix(path,a.root,"/after-repeat.txt"));
    CHECK(access(path,F_OK)==0);
    app_cleanup(&a);
    a=fresh();
    write=args("must-not-exist.txt");
    put(write,"content",str("not executed"));
    put(write,"expected_sha256",nullptr);
    last=arr();
    add(last,model_call("write","write_file",write));
    J *bad=model_call("malformed","read_file",args("stable.txt"));
    put(get(bad,"function"),"arguments",str("{} trailing garbage"));
    add(last,bad);
    CHECK(workflow(&a,{model_reply(last)})!=0);
    CHECK(strstr(a.error,"JSON 对象"));
    CHECK(!path_suffix(path,a.root,"/must-not-exist.txt"));
    CHECK(access(path,F_OK)!=0&&errno==ENOENT);
    app_cleanup(&a);
    a=fresh();
    fixture(&a,"/existing.txt","keep",4);
    write=args("existing.txt");
    put(write,"content",str("changed"));
    put(write,"expected_sha256",str("stale-hash"));
    CHECK(workflow(&a,{
        model_tool("conflict","write_file",write),
        model_tool("read","read_file",args("existing.txt")),
        model_reply(nullptr,"False success")
    })!=0);
    CHECK(strstr(a.error,"未恢复"));
    CHECK(!path_suffix(path,a.root,"/existing.txt"));
    char *kept=read_bytes(path,FILE_LIMIT,nullptr);
    CHECK(kept&&!strcmp(kept,"keep"));
    free(kept);
    app_cleanup(&a);
    // A shell fallback can produce exactly the file a stale edit attempted.
    for(const bool exact:{true,false}){
        a=fresh();
        fixture(&a,"/existing.txt","keep",4);
        J *edit=args("existing.txt");
        put(edit,"old_text",str("keep"));
        put(edit,"new_text",str("changed"));
        put(edit,"expected_sha256",str("stale-hash"));
        int rc=workflow(&a,{
            model_tool("conflict","edit_file",edit),
            model_tool("fallback","run_shell",command(exact?"printf changed > existing.txt":"printf different > existing.txt")),
            model_reply(nullptr,"Done")
        });
        CHECK((rc==0)==exact);
        app_cleanup(&a);
    }
    // Exploratory read_file miss on an optional file resolves once a subsequent read succeeds.
    a=fresh();
    fixture(&a,"/present.txt","present",7);
    CHECK(!workflow(&a,{
        model_tool("probe","read_file",args("optional-missing.toml")),
        model_tool("actual","read_file",args("present.txt")),
        model_reply(nullptr,"Found present.txt and answered.")
    }));
    CHECK(!strcmp(a.state,"本轮结束"));
    app_cleanup(&a);
}
static void test_native_error_flags(void){
    App a=fresh();
    J *m=obj();
    put(m,"role",str("tool"));
    put(m,"tool_call_id",str("nonzero"));
    put(m,"content",str("{\"exit_code\":7,\"output\":\"failed\"}"));
    add(a.messages,m);
    m=obj();
    put(m,"role",str("tool"));
    put(m,"tool_call_id",str("timeout"));
    put(m,"content",str("{\"exit_code\":0,\"timed_out\":true}"));
    add(a.messages,m);
    JsonPtr body(native_payload(a.config,a.messages,nullptr));
    J *messages=get(body.get(),"messages"),*content=get(at(messages,alen(messages)-1),"content");
    CHECK(alen(content)==2);
    CHECK(bget(at(content,0),"is_error"));
    CHECK(bget(at(content,1),"is_error"));
    app_cleanup(&a);
}
static void test_openai_loop(void){
    App a=fresh();
    json_object_put(a.config);
    a.config=config("test","openai");
    const char *responses[]={
        "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"tool_calls\":[{\"id\":\"write\",\"type\":\"function\",\"function\":{\"name\":\"write_file\",\"arguments\":\"{\\\"path\\\":\\\"hello.txt\\\",\\\"content\\\":\\\"hello C\\\",\\\"expected_sha256\\\":null}\"}}]}}]}", "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"tool_calls\":[{\"id\":\"read\",\"type\":\"function\",\"function\":{\"name\":\"read_file\",\"arguments\":\"{\\\"path\\\":\\\"hello.txt\\\"}\"}}]}}]}", "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"Created and checked.\"}}]}"
    };
    pid_t child=fake_server(&a,responses,3);
    int result=run_task(&a,"create and verify");
    server_done(child);
    CHECK(result==0);
    CHECK(!strcmp(a.state,"本轮结束"));
    J *request=capture(&a,2);
    CHECK(!strcmp(sget(request,"path"),"/v1/chat/completions"));
    CHECK(get(request,"authorization"));
    J *messages=get(get(request,"body"),"messages"),*last=at(messages,alen(messages)-1);
    CHECK(!strcmp(sget(last,"role"),"tool"));
    CHECK(strstr(sget(last,"content"),"hello C"));
    json_object_put(request);
    app_cleanup(&a);
}
static void test_anthropic_loop(void){
    App a=fresh();
    json_object_put(a.config);
    a.config=config("claude","anthropic");
    const char *responses[]={
        "{\"usage\":{\"input_tokens\":5,\"cache_read_input_tokens\":7,\"cache_creation_input_tokens\":11,\"output_tokens\":3},\"role\":\"assistant\",\"stop_reason\":\"tool_use\",\"content\":[{\"type\":\"thinking\",\"thinking\":\"private\",\"signature\":\"signed-value\"},{\"type\":\"tool_use\",\"id\":\"write\",\"name\":\"write_file\",\"input\":{\"path\":\"hello.txt\",\"content\":\"native C\",\"expected_sha256\":null}},{\"type\":\"tool_use\",\"id\":\"read\",\"name\":\"read_file\",\"input\":{\"path\":\"hello.txt\"}}]}", "{\"role\":\"assistant\",\"stop_reason\":\"end_turn\",\"content\":[{\"type\":\"text\",\"text\":\"Native done.\"}]}"
    };
    pid_t child=fake_server(&a,responses,2);
    int result=run_task(&a,"native create and read");
    server_done(child);
    CHECK(result==0);
    JsonPtr usage(load_tokens(a));CHECK(model_tokens(usage.get(),a.config)==26);
    J *r=capture(&a,1);
    CHECK(!get(r,"authorization"));
    CHECK(get(r,"key"));
    CHECK(get(r,"version"));
    CHECK(!strcmp(sget(r,"path"),"/v1/messages"));
    J *body=get(r,"body"),*messages=get(body,"messages");
    CHECK(!get(body,"system"));
    J *previous=at(messages,alen(messages)-2);
    CHECK(!strcmp(sget(at(get(previous,"content"),0),"signature"),"signed-value"));
    J *last=at(messages,alen(messages)-1);
    CHECK(!strcmp(sget(last,"role"),"user"));
    CHECK(alen(get(last,"content"))==2);
    CHECK(!strcmp(sget(at(get(last,"content"),0),"type"),"tool_result"));
    json_object_put(r);
    app_cleanup(&a);
}
static void test_failed_task(void){
    App a=fresh();
    json_object_put(a.config);
    a.config=config("test","openai");
    const char *responses[]={
        "{\"choices\":[{\"message\":{\"tool_calls\":[{\"id\":\"bad\",\"function\":{\"name\":\"run_shell\",\"arguments\":\"{\\\"command\\\":\\\"exit 7\\\"}\"}}]}}]}", "{\"choices\":[{\"message\":{\"content\":\"False success\"}}]}"
    };
    pid_t child=fake_server(&a,responses,2);
    int result=run_task(&a,"bad command");
    server_done(child);
    CHECK(result!=0);
    CHECK(!strcmp(a.state,"失败"));
    CHECK(!strstr(json_object_to_json_string(a.messages),"False success"));
    app_cleanup(&a);
}
static void test_menu(void){
    App a=fresh();
    int master;
    pid_t child=forkpty(&master,NULL,NULL,NULL);
    CHECK(child>=0);
    if(!child){
        execl("./build/desk","desk","--workspace",a.root,(char *)NULL);
        _exit(127);
    }
    const char *keys="3\n0\n";
    CHECK(write(master,keys,strlen(keys))==(ssize_t)strlen(keys));
    char output[16384];
    size_t used=0;bool eof_sent=false;
    double until=monotime()+5;
    while(used+1<sizeof output&&monotime()<until){
        struct pollfd p={
            master,POLLIN,0
        };
        int ready=poll(&p,1,100);
        if(ready<0)break;
        if(ready>0){
            ssize_t n=read(master,output+used,sizeof output-used-1);
            if(n<=0)break;
            used+=(size_t)n;
            std::string text(output,used);auto first=text.find("请选择编号：");
            if(!eof_sent&&first!=std::string::npos&&text.find("请选择编号：",first+1)!=std::string::npos){CHECK(write(master,"\x04",1)==1);eof_sent=true;}
        }
    }
    output[used]=0;
    close(master);
    int status;
    CHECK(waitpid(child,&status,0)==child);
    CHECK(WIFEXITED(status)&&!WEXITSTATUS(status));
    CHECK(strstr(output,"[1] 开始对话"));
    CHECK(strstr(output,"[1] OpenAI接口"));
    CHECK(strstr(output,"[2] Anthropic接口"));
    CHECK(!strstr(output,"API Key："));
    app_cleanup(&a);
}
static std::string task_state(Tasks &jobs,int id){
    JsonPtr list(jobs.snapshot());
    for(size_t i=0;i<alen(list.get());i++)if(iget(at(list.get(),i),"id",0)==id)return sget(at(list.get(),i),"state");
    return "missing";
}
static bool await_state(Tasks &jobs,int id,const std::string &state,double seconds=6){
    double until=monotime()+seconds;
    while(monotime()<until){if(task_state(jobs,id)==state)return true;usleep(10000);}
    return false;
}
/* The server replies only AFTER both requests arrive: serial execution deadlocks. */
static pid_t parallel_server(App &a){
    int fd=socket(AF_INET,SOCK_STREAM,0);CHECK(fd>=0);
    sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    CHECK(!bind(fd,reinterpret_cast<sockaddr *>(&address),sizeof address));
    socklen_t length=sizeof address;CHECK(!getsockname(fd,reinterpret_cast<sockaddr *>(&address),&length));CHECK(!listen(fd,4));
    put(a.config,"base_url",str(("http://127.0.0.1:"+std::to_string(ntohs(address.sin_port))+"/v1").c_str()));
    pid_t child=fork();CHECK(child>=0);
    if(!child){
        alarm(10);FILE *streams[2]{};std::string bodies[2];
        for(int i=0;i<2;i++){
            int client=accept(fd,nullptr,nullptr);if(client<0)_exit(2);
            streams[i]=fdopen(client,"r+");if(!streams[i])_exit(2);
            char *line=nullptr;size_t cap=0;long size=0;
            while(getline(&line,&cap,streams[i])>0&&strcmp(line,"\r\n"))if(!strncasecmp(line,"Content-Length:",15))size=strtol(line+15,nullptr,10);
            free(line);if(size<0||size>500000)_exit(2);
            bodies[i].resize(static_cast<size_t>(size));if(fread(bodies[i].data(),1,bodies[i].size(),streams[i])!=bodies[i].size())_exit(2);
        }
        if(bodies[0].find("alpha")!=std::string::npos&&bodies[0].find("beta")!=std::string::npos)_exit(3);
        if(bodies[1].find("alpha")!=std::string::npos&&bodies[1].find("beta")!=std::string::npos)_exit(3);
        std::string reply=model_reply(nullptr,"独立任务完成");
        for(FILE *stream:streams){fprintf(stream,"HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",reply.size(),reply.c_str());fclose(stream);}
        int client=accept(fd,nullptr,nullptr);if(client<0)_exit(2);
        FILE *stream=fdopen(client,"r+");if(!stream)_exit(2);
        char *line=nullptr;size_t cap=0;long size=0;
        while(getline(&line,&cap,stream)>0&&strcmp(line,"\r\n"))if(!strncasecmp(line,"Content-Length:",15))size=strtol(line+15,nullptr,10);
        free(line);if(size<0||size>500000)_exit(2);
        std::string continued(static_cast<size_t>(size),'\0');if(fread(continued.data(),1,continued.size(),stream)!=continued.size())_exit(2);
        if(continued.find("alpha")==std::string::npos||continued.find("followup")==std::string::npos||continued.find("beta")!=std::string::npos)_exit(3);
        fprintf(stream,"HTTP/1.1 200 OK\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",reply.size(),reply.c_str());fclose(stream);
        close(fd);_exit(0);
    }
    close(fd);return child;
}
static void test_parallel_tasks(void){
    App a=fresh();json_object_put(a.config);a.config=config("parallel","openai");
    pid_t server=parallel_server(a);
    {
        Tasks jobs("./build/desk");
        int first=jobs.start(a,"alpha 独立任务"),second=jobs.start(a,"beta 独立任务");
        CHECK(first==1&&second==2);
        CHECK(await_state(jobs,first,"已完成"));CHECK(await_state(jobs,second,"已完成"));
        CHECK(!jobs.cancel(first));CHECK(alen(a.messages)==0);
        CHECK(jobs.resume(first,"followup 继续原任务"));CHECK(!jobs.resume(first,"任务仍在执行"));
        CHECK(await_state(jobs,first,"已完成"));
    }
    server_done(server);app_cleanup(&a);
    a=fresh();json_object_put(a.config);a.config=config("approval","openai");a.yes=false;
    J *write=args("pending.txt");put(write,"content",str("approved only"));put(write,"expected_sha256",nullptr);
    std::string response=model_tool("write","write_file",write);const char *responses[]={response.c_str()};
    server=fake_server(&a,responses,1);
    {
        Tasks jobs("./build/desk");int id=jobs.start(a,"等待确认，禁止自动写入");CHECK(id==1);
        CHECK(await_state(jobs,id,"等待确认"));
        char path[PATH_MAX];CHECK(!path_suffix(path,a.root,"/pending.txt"));CHECK(access(path,F_OK)!=0);
        CHECK(jobs.cancel(id));CHECK(await_state(jobs,id,"已取消"));CHECK(access(path,F_OK)!=0);
    }
    server_done(server);app_cleanup(&a);
    a=fresh();json_object_put(a.config);a.config=config("cancel","openai");
    response=model_tool("run","run_shell",command("echo $$ > child.pid; sleep 30"));responses[0]=response.c_str();
    server=fake_server(&a,responses,1);
    {
        Tasks jobs("./build/desk");int id=jobs.start(a,"长命令取消测试");CHECK(id==1);
        char path[PATH_MAX];CHECK(!path_suffix(path,a.root,"/child.pid"));
        double until=monotime()+5;while(access(path,F_OK)&&monotime()<until){jobs.refresh();usleep(10000);}
        char *pid_text=read_bytes(path,100,nullptr);CHECK(pid_text);pid_t pid=static_cast<pid_t>(strtol(pid_text,nullptr,10));free(pid_text);
        CHECK(jobs.cancel(id));CHECK(await_state(jobs,id,"已取消"));
        until=monotime()+2;while(alive(pid)&&monotime()<until)usleep(10000);CHECK(!alive(pid));
    }
    server_done(server);app_cleanup(&a);
}
static void test_removed_tasks(){
    App a=fresh();json_object_put(a.config);a.config=config("removed-tasks","openai");
    const auto done=model_reply(nullptr,"done");
    const auto running=model_tool("run","run_shell",command("echo $$ > removed.pid; sleep 30"));
    std::vector<const char *> responses(34,done.c_str());responses.push_back(running.c_str());
    pid_t server=fake_server(&a,responses.data(),static_cast<int>(responses.size()));
#ifdef __APPLE__
    auto descriptors=[](){return static_cast<size_t>(std::distance(fs::directory_iterator("/dev/fd"),fs::directory_iterator{}));};
#else
    auto descriptors=[](){return static_cast<size_t>(std::distance(fs::directory_iterator("/proc/self/fd"),fs::directory_iterator{}));};
#endif
    {
        Tasks jobs("./build/desk");const auto before=descriptors();
        for(int i=0;i<34;i++){
            int id=jobs.start(a,"temporary conversation");CHECK(id>0);CHECK(await_state(jobs,id,"已完成"));
            CHECK(jobs.remove(id));CHECK(!jobs.remove(id));CHECK(!jobs.resume(id,"deleted context"));
            JsonPtr state(jobs.snapshot());CHECK(alen(state.get())==0);
            double until=monotime()+2;while(descriptors()>before&&monotime()<until){jobs.refresh();usleep(10000);}
            CHECK(descriptors()==before);
        }
        int id=jobs.start(a,"remove a running conversation");CHECK(id>0);
        auto path=std::string(a.root)+"/removed.pid";double until=monotime()+5;
        while(access(path.c_str(),F_OK)&&monotime()<until){jobs.refresh();usleep(10000);}
        char *pid_text=read_bytes(path.c_str(),100,nullptr);CHECK(pid_text);
        pid_t child=static_cast<pid_t>(strtol(pid_text,nullptr,10));free(pid_text);
        CHECK(child>0);CHECK(jobs.remove(id));
        JsonPtr state(jobs.snapshot());CHECK(alen(state.get())==0);
        until=monotime()+3;while((alive(child)||descriptors()>before)&&monotime()<until){jobs.refresh();usleep(10000);}
        CHECK(!alive(child));CHECK(descriptors()==before);
    }
    server_done(server);app_cleanup(&a);
}
static void test_parallel_resources(void){
    App a=fresh();json_object_put(a.config);a.config=config("locks","openai");
    char other[PATH_MAX];CHECK(!path_suffix(other,a.root,"/other"));CHECK(!mkdirs(other,0700));
    J *write=args("result.txt");put(write,"content",str("independent"));put(write,"expected_sha256",nullptr);
    std::string action=model_tool("write","write_file",write),done=model_reply(nullptr,"已核对");
    const char *responses[]={action.c_str(),action.c_str(),done.c_str()};pid_t server=fake_server(&a,responses,3);
    {
        ResourceLock held(a,false);CHECK(held.acquired());
        double start=monotime();{ResourceLock blocked(a,false);CHECK(!blocked.acquired());}CHECK(monotime()-start<1);
        Tasks jobs("./build/desk");int first=jobs.start(a,"等待同目录锁");CHECK(first==1);
        CHECK(await_state(jobs,first,"等待资源"));
        int second=jobs.start(a,"在另一个目录工作",other);CHECK(second==2);
        CHECK(await_state(jobs,second,"已完成"));CHECK(task_state(jobs,first)=="等待资源");
        CHECK(jobs.cancel(first));CHECK(await_state(jobs,first,"已取消"));
        char path[PATH_MAX];CHECK(!path_suffix(path,a.root,"/result.txt"));CHECK(access(path,F_OK)!=0);
        CHECK(!path_suffix(path,other,"/result.txt"));char *text=read_bytes(path,100,nullptr);CHECK(text&&!strcmp(text,"independent"));free(text);
    }
    server_done(server);app_cleanup(&a);
}
static std::string terminal_text(const std::string &bytes){
    std::string text;
    for(size_t i=0;i<bytes.size();){
        if(bytes[i]=='\x1b'&&i+1<bytes.size()&&bytes[i+1]=='['){i+=2;while(i<bytes.size()&&(static_cast<unsigned char>(bytes[i])<0x40||static_cast<unsigned char>(bytes[i])>0x7e))i++;if(i<bytes.size())i++;}
        else text+=bytes[i++];
    }
    return text;
}
static bool terminal_until(int fd,std::string &output,const char *needle){
    double until=monotime()+8;
    while(monotime()<until){
        if(output.find(needle)!=std::string::npos||terminal_text(output).find(needle)!=std::string::npos)return true;
        pollfd p{fd,POLLIN,0};if(poll(&p,1,100)<=0)continue;
        char buffer[4096];ssize_t n=read(fd,buffer,sizeof buffer);if(n<=0)break;
        output.append(buffer,static_cast<size_t>(n));
    }
    fprintf(stderr,"Terminal transcript:\n%s\n",output.c_str());return false;
}
static int reap_pty(int &master,pid_t child,std::string *tail=nullptr){
    if(master>=0)fcntl(master,F_SETFL,fcntl(master,F_GETFL)|O_NONBLOCK);
    int status=0;
    pid_t ended=0;
    double until=monotime()+12;
    while(monotime()<until){
        if(master>=0){
            char buf[4096];
            for(;;){
                ssize_t n=read(master,buf,sizeof buf);
                if(n>0){if(tail)tail->append(buf,static_cast<size_t>(n));}
                else{
                    if(n==0||(errno!=EAGAIN&&errno!=EWOULDBLOCK&&errno!=EINTR)){close(master);master=-1;}
                    break;
                }
            }
        }
        ended=waitpid(child,&status,WNOHANG);
        if(ended==child)break;
        usleep(10000);
    }
    if(ended!=child){
        fprintf(stderr,"reap_pty timeout waiting for pid %ld\n",static_cast<long>(child));
        kill(child,SIGKILL);
        waitpid(child,&status,0);
        if(master>=0){close(master);master=-1;}
        return -1;
    }
    if(master>=0){
        char buf[4096];
        while(ssize_t n=read(master,buf,sizeof buf)){
            if(n>0){if(tail)tail->append(buf,static_cast<size_t>(n));}
            else break;
        }
        close(master);
        master=-1;
    }
    CHECK(WIFEXITED(status));
    return WEXITSTATUS(status);
}
static void wait_for_chat_prompt(int master,const std::string &output,const char *after){
    auto offset=output.rfind(after);CHECK(offset!=std::string::npos);
    auto tail=output.substr(offset+strlen(after));
    CHECK(terminal_until(master,tail,"\r\n❯ "));
}
static void leave_chat_and_exit(int master,bool english=true){
    CHECK(write(master,"\x04",1)==1);
    const char *picker=english?"Choose a conversation":"选择对话";
    std::string output;CHECK(terminal_until(master,output,picker));
    output.erase(0,output.find(picker));
    CHECK(terminal_until(master,output,english?"Select a number:":"请选择编号："));
    output.clear();
    CHECK(write(master,"0\n",2)==2);
    CHECK(terminal_until(master,output,english?"[1] Start chat":"[1] 开始对话"));
    output.erase(0,output.find(english?"[1] Start chat":"[1] 开始对话"));
    CHECK(terminal_until(master,output,english?"Select a number:":"请选择编号："));
    CHECK(write(master,"0\n",2)==2);
}
static void test_task_switch_approval(bool allow=true){
    App a=fresh();json_object_put(a.config);a.config=config("switch","openai");
    J *write=args("confirmed.txt");put(write,"content",str("user approved"));put(write,"expected_sha256",nullptr);
    std::string action=model_tool("write","write_file",write),done=model_reply(nullptr,"已核对"),continued=model_reply(nullptr,"继续检查完成");
    const char *responses[]={action.c_str(),done.c_str(),continued.c_str()};pid_t server=fake_server(&a,responses,allow?3:1);
    int master=-1;pid_t child=forkpty(&master,nullptr,nullptr,nullptr);CHECK(child>=0);
    if(!child){
        setenv("DESK_BASE_URL",sget(a.config,"base_url"),1);setenv("DESK_MODEL","model-test",1);setenv("DESK_API_KEY","fake-test-key",1);setenv("DESK_API_TYPE","openai",1);
        execl("./build/desk","desk","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);
    }
    std::string output;
    const char *keys="1\n1\n创建文件\n";CHECK(::write(master,keys,strlen(keys))==static_cast<ssize_t>(strlen(keys)));
    CHECK(terminal_until(master,output,"[3] 查看完整操作 [0] 取消："));
    char path[PATH_MAX];CHECK(!path_suffix(path,a.root,"/confirmed.txt"));CHECK(access(path,F_OK)!=0);
    output.clear();CHECK(::write(master,"\x04",1)==1);
    CHECK(terminal_until(master,output,"选择对话"));
    output.clear();CHECK(::write(master,"1\n",2)==2);
    CHECK(terminal_until(master,output,"[3] 查看完整操作 [0] 取消："));
    output.clear();CHECK(::write(master,allow?"1\n":"2\n",2)==2);
    CHECK(terminal_until(master,output,allow?"已核对":"用户拒绝写入"));
    CHECK(terminal_until(master,output,allow?"已完成 · 创建文件":"已取消 · 创建文件"));
    if(allow){
        const char *next="再检查文件\n";CHECK(::write(master,next,strlen(next))==static_cast<ssize_t>(strlen(next)));
        CHECK(terminal_until(master,output,"继续检查完成"));
    }
    CHECK(output.find("任务管理")==std::string::npos);
    CHECK(output.find("fake-test-key")==std::string::npos);
    output.clear();leave_chat_and_exit(master,false);
    CHECK(reap_pty(master,child,&output)==0);
    char *text=read_bytes(path,100,nullptr);CHECK(allow?(text&&!strcmp(text,"user approved")):!text);free(text);
    CHECK(output.find("fake-test-key")==std::string::npos);
    server_done(server);app_cleanup(&a);
}
static void test_language_preferences(void){
    App a=fresh();json_object_put(a.config);a.config=config("unchanged-model","openai");
    std::string before=json_object_to_json_string_ext(a.config,JSON_C_TO_STRING_PLAIN);
    std::string store=json_object_to_json_string_ext(a.store,JSON_C_TO_STRING_PLAIN);
    J *user=obj();put(user,"role",str("user"));put(user,"content",str("Keep my request exactly."));add(a.messages,user);
    CHECK(save_language(a,"en"));CHECK(!strcmp(language_code(),"en"));
    CHECK(!strcmp(tr("等待任务"),"Waiting for a task"));
    CHECK(!strcmp(tr("文件超过 256 KB 限制。"),"The file exceeds the 256 KB limit."));
    CHECK(!strcmp(tr("修改后的文件超过 256 KB 限制。"),"The edited file exceeds the 256 KB limit."));
    CHECK(!strcmp(tr("无法读取文件，文件可能不是普通文件或超过 256 KB。"),"Could not read the file. It may not be a regular file or may exceed 256 KB."));
    CHECK(!strcmp(tr("-p 需要一个需求文本。\n"),"-p requires a prompt.\n"));
    CHECK(before==json_object_to_json_string_ext(a.config,JSON_C_TO_STRING_PLAIN));
    CHECK(store==json_object_to_json_string_ext(a.store,JSON_C_TO_STRING_PLAIN));
    CHECK(alen(a.messages)==1&&!strcmp(sget(at(a.messages,0),"content"),"Keep my request exactly."));
    char path[PATH_MAX];CHECK(!path_suffix(path,a.config_dir,"/ui.json"));
    char *text=read_bytes(path,4096,nullptr);CHECK(text);JsonPtr pref(json_tokener_parse(text));free(text);
    CHECK(json_object_object_length(pref.get())==1);CHECK(!strcmp(sget(pref.get(),"language"),"en"));
    CHECK(!path_suffix(path,a.config_dir,"/settings.json"));CHECK(access(path,F_OK)!=0);
    unsetenv("DESK_LANG");char program[]="desk";char *args[]={program,nullptr};
    CHECK(set_language("zh"));CHECK(language_init(1,args));CHECK(!strcmp(language_code(),"en"));
    CHECK(!setenv("DESK_LANG","zh",1));CHECK(language_init(1,args));CHECK(!strcmp(language_code(),"zh"));
    char flag[]="--lang",english[]="en",help[]="--help";char *override_args[]={program,help,flag,english,nullptr};
    CHECK(language_init(4,override_args));CHECK(!strcmp(language_code(),"en"));
    unsetenv("DESK_LANG");CHECK(save_language(a,"zh"));CHECK(!strcmp(language_code(),"zh"));
    app_cleanup(&a);
}
static void test_english_menu(void){
    App a=fresh();int master=-1;pid_t child=forkpty(&master,nullptr,nullptr,nullptr);CHECK(child>=0);
    if(!child){execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
    std::string output;CHECK(terminal_until(master,output,"[1] Start chat"));
    CHECK(terminal_until(master,output,"[3] Add model"));CHECK(output.find("[2] Select model")!=std::string::npos);
    CHECK(write(master,"3\n",2)==2);CHECK(terminal_until(master,output,"[1] OpenAI API"));
    CHECK(terminal_until(master,output,"[2] Anthropic API"));
    const char *switch_zh="0\n5\n1\n1\n0\n";CHECK(write(master,switch_zh,strlen(switch_zh))==static_cast<ssize_t>(strlen(switch_zh)));
    CHECK(terminal_until(master,output,"[1] 开始对话"));
    auto zh_tail=output.substr(output.rfind("[1] 开始对话"));
    CHECK(terminal_until(master,zh_tail,"请选择编号："));
    CHECK(write(master,"\x04",1)==1);
    CHECK(reap_pty(master,child)==0);
    app_cleanup(&a);
}
static void test_no_extra_model_prompts(void){
    App a=fresh();CHECK(set_language("en"));
    CHECK(!workflow(&a,{model_reply(nullptr,"Provider reply, unchanged.")}));
    JsonPtr request(capture(&a,0));J *body=get(request.get(),"body"),*messages=get(body,"messages");
    CHECK(!strcmp(sget(body,"model"),"model-test"));CHECK(alen(messages)==1);
    CHECK(!strcmp(sget(at(messages,0),"role"),"user"));CHECK(!strcmp(sget(at(messages,0),"content"),"完成任务并检查实际结果"));
    CHECK(!get(body,"system"));CHECK(!strcmp(sget(at(a.messages,alen(a.messages)-1),"content"),"Provider reply, unchanged."));
    CHECK(set_language("zh"));app_cleanup(&a);
}
static void test_numeric_request(void){
    App a=fresh();json_object_put(a.config);a.config=config("numeric","openai");
    std::string reply=model_reply(nullptr,"数字需求已收到");std::string zero=model_reply(nullptr,"零也是需求");const char *responses[]={reply.c_str(),zero.c_str()};pid_t server=fake_server(&a,responses,2);
    int master=-1;pid_t child=forkpty(&master,nullptr,nullptr,nullptr);CHECK(child>=0);
    if(!child){
        setenv("DESK_BASE_URL",sget(a.config,"base_url"),1);setenv("DESK_MODEL","model-test",1);setenv("DESK_API_KEY","fake-test-key",1);setenv("DESK_API_TYPE","openai",1);
        execl("./build/desk","desk","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);
    }
    const char *keys="1\n1\n1\n";CHECK(write(master,keys,strlen(keys))==static_cast<ssize_t>(strlen(keys)));
    std::string output;CHECK(terminal_until(master,output,"数字需求已收到"));
    CHECK(write(master,"0\n",2)==2);CHECK(terminal_until(master,output,"零也是需求"));
    wait_for_chat_prompt(master,output,"零也是需求");leave_chat_and_exit(master,false);CHECK(reap_pty(master,child)==0);
    server_done(server);JsonPtr request(capture(&a,0));J *messages=get(get(request.get(),"body"),"messages");
    CHECK(alen(messages)==1&&!strcmp(sget(at(messages,0),"role"),"user"));CHECK(!strcmp(sget(at(messages,0),"content"),"1"));
    CHECK(output.find("[y/N]")==std::string::npos&&output.find("/help")==std::string::npos);
    JsonPtr next(capture(&a,1));J *history=get(get(next.get(),"body"),"messages");CHECK(!strcmp(sget(at(history,alen(history)-1),"content"),"0"));
    app_cleanup(&a);
}
static void test_numeric_settings(void){
    App a=fresh();int master=-1;pid_t child=forkpty(&master,nullptr,nullptr,nullptr);CHECK(child>=0);
    if(!child){execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
    const char *keys="5\n2\n1\n3\n2\n0\n0\n";CHECK(write(master,keys,strlen(keys))==static_cast<ssize_t>(strlen(keys)));
    std::string output;CHECK(terminal_until(master,output,"Approve file edits (this run)"));
    CHECK(reap_pty(master,child,&output)==0);
    CHECK(output.find("[6] View status")==std::string::npos);CHECK(output.find("[5] Settings")!=std::string::npos);CHECK(output.find("[4] Tasks")==std::string::npos);
    CHECK(output.find("/desktop")==std::string::npos&&output.find("/permissions")==std::string::npos);
    CHECK(output.find("\n  Task:")==std::string::npos&&output.find("\n  Desktop:")==std::string::npos);
    char path[PATH_MAX];CHECK(!path_suffix(path,a.config_dir,"/settings.json"));CHECK(access(path,F_OK)!=0);
    app_cleanup(&a);
}
static void test_settings_redraw(){
    App a=fresh();int master=-1;struct winsize window{40,110,0,0};pid_t child=forkpty(&master,nullptr,nullptr,&window);CHECK(child>=0);
    if(!child){setenv("TERM","xterm-256color",1);setenv("NO_COLOR","1",1);execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
    std::string output;CHECK(terminal_until(master,output,"Select a number:"));
    const char *keys=" 5 \n2\n1\n";CHECK(write(master,keys,strlen(keys))==static_cast<ssize_t>(strlen(keys)));
    output.clear();CHECK(terminal_until(master,output,"Desktop tools enabled"));
    CHECK(output.rfind("\033[1;1H\033[J")!=std::string::npos);output.erase(0,output.rfind("\033[1;1H\033[J"));
    CHECK(terminal_until(master,output,"Select a number:"));auto screen=output;
    CHECK(screen.find("[1] Interface language")!=std::string::npos);
    CHECK(screen.find("Reasoning mode")==std::string::npos);
    CHECK(screen.find("Change model ID")==std::string::npos);
    CHECK(screen.find("Desktop tools enabled")!=std::string::npos);
    CHECK(screen.find("[1] Enable")==std::string::npos);
    // A failed connection test remains visible on the settings page.
    output.clear();CHECK(write(master,"5\n",2)==2);
    CHECK(terminal_until(master,output,"Add a model and enter an API key first."));CHECK(terminal_until(master,output,"Select a number:"));
    CHECK(output.rfind("\033[1;1H\033[J")!=std::string::npos);
    screen=output.substr(output.rfind("\033[1;1H\033[J"));
    CHECK(screen.find("Add a model and enter an API key first.")!=std::string::npos);CHECK(screen.find("[1] Interface language")!=std::string::npos);
    // Saving a language preference should produce one visible notice, not a duplicate.
    output.clear();CHECK(write(master,"1\n2\n",4)==4);
    CHECK(terminal_until(master,output,"Language changed to English."));
    size_t first_notice=output.find("Language changed to English."),last_notice=output.rfind("Language changed to English.");
    CHECK(first_notice==last_notice);
    output.erase(0,first_notice);CHECK(terminal_until(master,output,"Select a number:"));
    // EOF from a settings submenu must terminate without redrawing forever.
    output.clear();CHECK(write(master,"2\n",2)==2);CHECK(terminal_until(master,output,"[1] Enable"));
    // Wait for the submenu's own input prompt (after [1] Enable) before sending EOF.
    output.erase(0,output.rfind("[1] Enable"));
    CHECK(terminal_until(master,output,"Select a number:"));
    CHECK(write(master,"\x04",1)==1);
    CHECK(reap_pty(master,child)==0);app_cleanup(&a);
}
static void test_approval_modes(void){
    App a=fresh();a.yes=false;
    CHECK(approval_required(a,Operation::FileEdit));CHECK(approval_required(a));
    a.auto_edit=true;CHECK(!approval_required(a,Operation::FileEdit));CHECK(approval_required(a));
    JsonPtr write(args("automatic.txt"));put(write.get(),"content",str("first"));put(write.get(),"expected_sha256",nullptr);
    JsonPtr result(tool_call(&a,"write_file",write.get()));CHECK(bget(result.get(),"verified"));
    JsonPtr path(args("automatic.txt"));result.reset(tool_call(&a,"read_file",path.get()));std::string hash=sget(result.get(),"sha256");
    put(path.get(),"old_text",str("first"));put(path.get(),"new_text",str("second"));put(path.get(),"expected_sha256",str(hash.c_str()));
    result.reset(tool_call(&a,"edit_file",path.get()));CHECK(bget(result.get(),"verified"));
    put(write.get(),"path",str("../outside.txt"));result.reset(tool_call(&a,"write_file",write.get()));CHECK(get(result.get(),"error"));
    // A redirected foreground cannot approve commands or desktop actions in assisted mode.
    int saved=dup(STDIN_FILENO),null=open("/dev/null",O_RDONLY);CHECK(saved>=0&&null>=0);CHECK(dup2(null,STDIN_FILENO)>=0);close(null);
    JsonPtr cmd(command("touch forbidden.txt"));result.reset(tool_call(&a,"run_shell",cmd.get()));CHECK(bget(result.get(),"denied"));
    a.desktop=true;JsonPtr desktop(obj());put(desktop.get(),"ref",str("invalid"));put(desktop.get(),"action",str("invoke"));result.reset(tool_call(&a,"desktop_action",desktop.get()));CHECK(bget(result.get(),"denied"));
    CHECK(dup2(saved,STDIN_FILENO)>=0);close(saved);
    a.yes=true;CHECK(!approval_required(a));CHECK(!approval_required(a,Operation::FileEdit));
    CHECK(set_language("en"));CHECK(!strcmp(permission_name(a),"Full access"));a.yes=false;CHECK(!strcmp(permission_name(a),"Approve file edits"));a.auto_edit=false;CHECK(!strcmp(permission_name(a),"Ask for approval"));CHECK(set_language("zh"));
    app_cleanup(&a);
}
// The API layer must stream text as it arrives and still rebuild a normal
// response, for both protocols.
static void test_streaming(void){
    for(int native=0;native<2;native++){
        App a=fresh();json_object_put(a.config);a.config=config(native?"stream-native":"stream-openai",native?"anthropic":"openai");
        std::string reply;
        if(native){
            reply="data: {\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":3,\"output_tokens\":1}}}\n\n"
                  "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
                  "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"流式\"}}\n\n"
                  "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"回复\"}}\n\n"
                  "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"},\"usage\":{\"output_tokens\":4}}\n\n"
                  "data: {\"type\":\"message_stop\"}\n\n";
        }else{
            reply="data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"流式\"}}]}\n\n"
                  "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"回复\"}}]}\n\n"
                  "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}],\"usage\":{\"total_tokens\":7}}\n\n"
                  "data: [DONE]\n\n";
        }
        const char *responses[]={reply.c_str()};
        pid_t server=fake_server(&a,responses,1);
        std::string seen;
        a.stream_text=[&seen](const std::string &part){seen+=part;};
        JsonPtr result(api_complete(&a,a.config,a.messages,nullptr));
        a.stream_text=nullptr;
        CHECK(result);
        CHECK(!strcmp(sget(result.get(),"content"),"流式回复"));
        CHECK(seen=="流式回复"); // delivered incrementally, not after the fact
        JsonPtr request(capture(&a,0));
        CHECK(json_object_get_boolean(get(get(request.get(),"body"),"stream")));
        server_done(server);
        app_cleanup(&a);
    }
}
static void test_streamed_tools(void){
    for(bool native:{false,true}){
        for(int scenario=0;scenario<3;scenario++){
            bool disconnect=scenario==1,complete=scenario==2;
            App a=fresh();
            json_object_put(a.config);
            a.config=config("incomplete-stream",native?"anthropic":"openai");
            std::string reply,terminal;
            if(native){
                reply=R"(data: {"type":"content_block_start","index":0,"content_block":{"type":"tool_use","id":"write","name":"write_file","input":{}}})" "\n\n"
                      R"(data: {"type":"content_block_delta","index":0,"delta":{"type":"input_json_delta","partial_json":"{\"path\":\"stream-side-effect.txt\",\"content\":\"created\",\"expected_sha256\":null}"}})" "\n\n"
                      R"(data: {"type":"content_block_stop","index":0})" "\n\n"
                      R"(data: {"type":"message_delta","delta":{"stop_reason":"tool_use"}})" "\n\n";
                terminal=R"(data: {"type":"message_stop"})" "\n\n";
            }else{
                reply=R"(data: {"choices":[{"delta":{"tool_calls":[{"index":0,"id":"write","function":{"name":"write_file","arguments":"{\"path\":\"stream-side-effect.txt\",\"content\":\"created\",\"expected_sha256\":null}"}}]}}]})" "\n\n"
                      R"(data: {"choices":[{"delta":{},"finish_reason":"tool_calls"}]})" "\n\n";
                terminal="data: [DONE]\n\n";
            }
            // A clean EOF without a terminal event is invalid, as is an HTTP
            // transfer failure even if the terminal event already arrived.
            if(disconnect||complete)reply+=terminal;
            const char *done=native?R"({"stop_reason":"end_turn","content":[{"type":"text","text":"Created."}]})"
                                   :R"({"choices":[{"message":{"role":"assistant","content":"Created."}}]})";
            const char *responses[]={reply.c_str(),done};
            pid_t server=fake_server(&a,responses,complete?2:1,200,0,false,disconnect);
            CHECK((run_task(&a,"create a file")==0)==complete);
            char path[PATH_MAX];CHECK(!path_suffix(path,a.root,"/stream-side-effect.txt"));
            CHECK((access(path,F_OK)==0)==complete);
            server_done(server);
            app_cleanup(&a);
        }
    }
}
static void test_reasoning_modes(void){
    for(bool native:{false,true}){
        App a=fresh();json_object_put(a.config);a.config=config("reasoning",native?"anthropic":"openai");
        J *user=obj();put(user,"role",str("user"));put(user,"content",str("Keep this exact request."));add(a.messages,user);
        const char *openai[]={"none","minimal","low","medium","high","xhigh"};
        const char *anthropic[]={"none","low","medium","high","xhigh","max"};const char **levels=native?anthropic:openai;
        std::string reply=native?"{\"stop_reason\":\"end_turn\",\"content\":[{\"type\":\"text\",\"text\":\"unchanged\"}]}":model_reply(nullptr,"unchanged");
        std::vector<const char *> responses(8,reply.c_str());pid_t server=fake_server(&a,responses.data(),static_cast<int>(responses.size()));
        std::string before=json_object_to_json_string_ext(a.messages,JSON_C_TO_STRING_PLAIN),model=sget(a.config,"model");int tokens=iget(a.config,"max_tokens",4096);
        for(int i=0;i<8;i++){
            JsonPtr candidate(copy(a.config));if(i==0||i==7)json_object_object_del(candidate.get(),"reasoning_effort");else put(candidate.get(),"reasoning_effort",str(levels[i-1]));
            CHECK(!save_config(&a,candidate.get(),false));CHECK(before==json_object_to_json_string_ext(a.messages,JSON_C_TO_STRING_PLAIN));CHECK(model==sget(a.config,"model"));CHECK(tokens==iget(a.config,"max_tokens",4096));
            App reload;CHECK(!store_load(&reload));CHECK(!strcmp(sget(reload.config,"reasoning_effort"),sget(a.config,"reasoning_effort")));app_cleanup(&reload);
            JsonPtr result(api_complete(&a,a.config,a.messages,nullptr));CHECK(result);CHECK(!strcmp(sget(result.get(),"content"),"unchanged"));
            JsonPtr request(capture(&a,i));J *body=get(request.get(),"body");CHECK(!get(body,"system"));CHECK(model==sget(body,"model"));CHECK(alen(get(body,"messages"))==1);
            if(i==0||i==7){CHECK(!get(body,"reasoning_effort"));CHECK(!get(body,"thinking"));CHECK(!get(body,"output_config"));}
            else if(!native)CHECK(!strcmp(sget(body,"reasoning_effort"),levels[i-1]));
            else if(i==1){CHECK(!strcmp(sget(get(body,"thinking"),"type"),"disabled"));CHECK(!get(body,"output_config"));}
            else{CHECK(!strcmp(sget(get(body,"thinking"),"type"),"adaptive"));CHECK(!strcmp(sget(get(body,"output_config"),"effort"),levels[i-1]));CHECK(iget(body,"max_tokens",0)==tokens);}
            // OpenAI streams report usage only when asked for it.
            if(!native)CHECK(bget(get(body,"stream_options"),"include_usage"));
            else CHECK(!get(body,"stream_options"));
        }
        server_done(server);
        put(a.config,"reasoning_effort",str("xhigh"));const char *rejected[]={"{\"error\":{\"message\":\"unsupported effort\"}}"};server=fake_server(&a,rejected,1,400);
        JsonPtr failure(api_complete(&a,a.config,a.messages,nullptr));CHECK(!failure);CHECK(strstr(a.error,"400"));CHECK(strstr(a.error,"推理"));CHECK(!strcmp(sget(a.config,"reasoning_effort"),"xhigh"));CHECK(model==sget(a.config,"model"));CHECK(before==json_object_to_json_string_ext(a.messages,JSON_C_TO_STRING_PLAIN));server_done(server);
        put(a.config,"reasoning_effort",str("invalid"));CHECK(config_valid(&a,a.config));put(a.config,"reasoning_effort",json_object_new_int(5));CHECK(config_valid(&a,a.config));
        put(a.config,"reasoning_effort",str("minimal"));CHECK(native?config_valid(&a,a.config)!=0:config_valid(&a,a.config)==0);
        app_cleanup(&a);
    }
}
static void test_assisted_worker(void){
    App a=fresh();json_object_put(a.config);a.config=config("assisted","openai");a.yes=false;a.auto_edit=true;put(a.config,"reasoning_effort",str("high"));
    J *write=args("assisted.txt");put(write,"content",str("auto-approved"));put(write,"expected_sha256",nullptr);
    std::string first=model_tool("write","write_file",write),second=model_tool("run","run_shell",command("touch command-must-wait.txt"));first.insert(first.size()-1,",\"usage\":{\"total_tokens\":17}");
    second.insert(second.size()-1,",\"usage\":{\"prompt_tokens\":19,\"completion_tokens\":4}");
    const char *responses[]={first.c_str(),second.c_str()};pid_t server=fake_server(&a,responses,2);
    {
        Tasks jobs("./build/desk");int id=jobs.start(a,"edit then ask for command approval");CHECK(id==1);
        a.auto_edit=false;a.yes=true;put(a.config,"reasoning_effort",str("low"));
        CHECK(await_state(jobs,id,"等待确认"));JsonPtr usage(load_tokens(a));CHECK(model_tokens(usage.get(),a.config)==40);char path[PATH_MAX];CHECK(!path_suffix(path,a.root,"/assisted.txt"));char *content=read_bytes(path,100,nullptr);CHECK(content&&!strcmp(content,"auto-approved"));free(content);
        CHECK(!path_suffix(path,a.root,"/command-must-wait.txt"));CHECK(access(path,F_OK)!=0);
        JsonPtr request(capture(&a,1));CHECK(!strcmp(sget(get(request.get(),"body"),"reasoning_effort"),"high"));
        CHECK(jobs.cancel(id));CHECK(await_state(jobs,id,"已取消"));CHECK(access(path,F_OK)!=0);
    }
    server_done(server);app_cleanup(&a);
}
static void type_terminal(int fd,std::string &output,const std::string &text);
static void test_chat_mode_menu(void){
    App a=fresh();
    json_object_put(a.config);
    a.config=config("modes","openai");
    put(a.config,"reasoning_effort",str("low"));
    CHECK(!save_config(&a,a.config));
    int master=-1;
    auto launch=[&]{
        pid_t child=forkpty(&master,nullptr,nullptr,nullptr);
        CHECK(child>=0);
        if(!child){
            execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));
            _exit(127);
        }
        return child;
    };
    auto finish=[&](pid_t child){
        leave_chat_and_exit(master);
        CHECK(reap_pty(master,child)==0);
    };
    std::string output;
    auto picker=[&]{
        output.clear();
        CHECK(write(master,"\x04",1)==1);
        CHECK(terminal_until(master,output,"Choose a conversation"));
        CHECK(terminal_until(master,output,"Select a number:"));
    };

    pid_t child=launch();
    type_terminal(master,output,"1\n1\n/\n2\n5\n/\n3\n2\n");
    CHECK(terminal_until(master,output,"Reasoning: High · Approval: Approve file edits"));
    CHECK(output.find("[6] Extra high (xhigh)")!=std::string::npos);
    CHECK(output.find("[3] Full access")!=std::string::npos);
    CHECK(output.find("[1] Enter a request")==std::string::npos);
    wait_for_chat_prompt(master,output,"Reasoning: High · Approval: Approve file edits");
    picker();
    output.clear();
    type_terminal(master,output,"2\n");
    CHECK(terminal_until(master,output,"Reasoning: Low · Approval: Ask for approval"));
    type_terminal(master,output,"/\n2\n7\n/\n3\n3\n");
    const char *second="Reasoning: Provider default (unspecified) · Approval: Full access";
    CHECK(terminal_until(master,output,second));
    wait_for_chat_prompt(master,output,second);
    finish(child);

    JsonPtr entries(history_list(a));
    CHECK(alen(entries.get())==2);
    CHECK(!strcmp(sget(at(entries.get(),0),"approval_mode"),"full"));
    CHECK(!strcmp(sget(at(entries.get(),1),"reasoning_effort"),"high"));
    CHECK(!get(at(entries.get(),0),"api_key"));
    App reloaded;
    CHECK(!store_load(&reloaded));
    CHECK(!strcmp(sget(reloaded.config,"reasoning_effort"),"low"));
    app_cleanup(&reloaded);

    child=launch();
    output.clear();
    type_terminal(master,output,"1\n1\n");
    CHECK(terminal_until(master,output,second));
    wait_for_chat_prompt(master,output,second);
    picker();
    output.clear();
    type_terminal(master,output,"2\n");
    const char *first="Reasoning: High · Approval: Approve file edits";
    CHECK(terminal_until(master,output,first));
    wait_for_chat_prompt(master,output,first);
    finish(child);
    app_cleanup(&a);
}
static void test_chat_exit_paths(void){
    for(int route=0;route<5;route++){
        App a=fresh();json_object_put(a.config);a.config=config("exit","openai");put(a.config,"base_url",str("http://127.0.0.1:1/v1"));CHECK(!save_config(&a,a.config));
        int master=-1;pid_t child=forkpty(&master,nullptr,nullptr,nullptr);CHECK(child>=0);
        if(!child){execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
        std::string output;
        if(route==4){CHECK(terminal_until(master,output,"[0] Exit"));}
        else{
            CHECK(write(master,"1\n1\n",4)==4);CHECK(terminal_until(master,output,"Approval: Ask for approval\r\n❯ "));output.clear();
            if(route==1){CHECK(write(master,"\n",1)==1);CHECK(terminal_until(master,output,"❯ "));CHECK(output.find("Approval:")==std::string::npos);}
            else if(route==2){CHECK(kill(child,SIGINT)==0);CHECK(terminal_until(master,output,"❯ "));CHECK(output.find("Approval:")==std::string::npos);}
            else if(route==3){CHECK(write(master,"/\n2\n",4)==4);CHECK(terminal_until(master,output,"[7] Restore provider default"));}
        }
        CHECK(kill(child,0)==0);
        if(route==4){CHECK(terminal_until(master,output,"Select a number:"));CHECK(write(master,"0\n",2)==2);}
        else{if(route==3){output.erase(0,output.find("[7] Restore provider default"));CHECK(terminal_until(master,output,"Select a number:"));}leave_chat_and_exit(master);}
        CHECK(reap_pty(master,child)==0);CHECK(output.find("Thinking...")==std::string::npos);app_cleanup(&a);
    }
}
static void test_compact_output(void){
    CHECK(set_language("zh"));
    for(bool verbose:{false,true}){
        App a=fresh();a.verbose=verbose;
        J *write=args("private-content.txt");put(write,"content",str("hidden-file-contents"));put(write,"expected_sha256",nullptr);
        J *calls=arr();add(calls,model_call("write","write_file",write));
        std::vector<std::string> replies={model_reply(calls,"hidden-intermediate-comment"),model_tool("run","run_shell",command("printf 'hidden-command-output'")),model_reply(nullptr,"Final reply, unchanged.")};
        fflush(stdout);FILE *log=tmpfile();CHECK(log);int saved=dup(STDOUT_FILENO);CHECK(saved>=0);CHECK(dup2(fileno(log),STDOUT_FILENO)>=0);
        int rc=workflow(&a,replies);fflush(stdout);CHECK(dup2(saved,STDOUT_FILENO)>=0);close(saved);
        long size=ftell(log);CHECK(size>=0);rewind(log);std::string output(static_cast<size_t>(size),'\0');CHECK(fread(output.data(),1,output.size(),log)==output.size());fclose(log);CHECK(!rc);
        CHECK(output.find("Final reply, unchanged.")!=std::string::npos);
        CHECK((output.find("hidden-file-contents")!=std::string::npos)==verbose);
        CHECK((output.find("hidden-intermediate-comment")!=std::string::npos)==verbose);
        CHECK((output.find("hidden-command-output")!=std::string::npos)==verbose);
        CHECK((output.find("正在思考…")!=std::string::npos)==!verbose);
        std::string history=json_object_to_json_string_ext(a.messages,JSON_C_TO_STRING_PLAIN);CHECK(history.find("hidden-command-output")!=std::string::npos);CHECK(history.find("hidden-intermediate-comment")!=std::string::npos);
        app_cleanup(&a);
    }

    App a=fresh();
    a.max_steps=0;
    a.conversation_worker=true;
    a.task_events=open("/dev/null",O_WRONLY);
    CHECK(a.task_events>=0);
    std::vector<std::string> replies;
    for(int i=0;i<22;++i){
        const std::string id="command-"+std::to_string(i);
        replies.push_back(model_tool(id.c_str(),"run_shell",command("true")));
    }
    fixture(&a,"/first.txt","first",5);
    fixture(&a,"/second.txt","second",6);
    replies.push_back(model_tool("first","read_file",args("first.txt")));
    replies.push_back(model_tool("second","read_file",args("second.txt")));
    replies.push_back(model_reply(nullptr,"Finished commands and reads."));

    fflush(stdout);
    FILE *log=tmpfile();
    CHECK(log);
    int saved=dup(STDOUT_FILENO);
    CHECK(saved>=0&&dup2(fileno(log),STDOUT_FILENO)>=0);
    const int rc=workflow(&a,replies);
    fflush(stdout);
    CHECK(dup2(saved,STDOUT_FILENO)>=0);
    close(saved);
    const long size=ftell(log);
    CHECK(size>=0);
    rewind(log);
    std::string output(static_cast<size_t>(size),'\0');
    CHECK(fread(output.data(),1,output.size(),log)==output.size());
    fclose(log);
    CHECK(!rc&&output.find("Finished commands and reads.")!=output.npos);
    for(const auto *label:{"正在执行命令…","正在读取文件…"}){
        const auto first=output.find(label);
        CHECK(first!=output.npos&&output.find(label,first+1)==output.npos);
    }
    close(a.task_events);
    a.task_events=-1;
    app_cleanup(&a);
}
static void test_exit_during_work(void){
    for(bool command_running:{false,true}){
        App a=fresh();json_object_put(a.config);a.config=config("exit-active","openai");
        std::string reply=command_running?model_tool("run","run_shell",command("echo $$ > running.pid; sleep 30")):model_reply(nullptr,"must not wait for this reply");const char *responses[]={reply.c_str()};pid_t server=fake_server(&a,responses,1,200,command_running?0:8000);CHECK(!save_config(&a,a.config));
        int master=-1;pid_t child=forkpty(&master,nullptr,nullptr,nullptr);CHECK(child>=0);
        if(!child){execl("./build/desk","desk","--lang","en","--yes","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
        const char *keys="1\n1\nwork\n";CHECK(write(master,keys,strlen(keys))==static_cast<ssize_t>(strlen(keys)));
        std::string output;CHECK(terminal_until(master,output,command_running?"Running a command...":"Thinking..."));
        char path[PATH_MAX];CHECK(!path_suffix(path,a.root,command_running?"/running.pid":"/request-0.json"));double until=monotime()+5;while(access(path,F_OK)&&monotime()<until)usleep(10000);CHECK(access(path,F_OK)==0);
        pid_t process=-1;if(command_running){char *id=read_bytes(path,100,nullptr);CHECK(id);process=static_cast<pid_t>(strtol(id,nullptr,10));free(id);}
        double exit_started=monotime();leave_chat_and_exit(master);CHECK(monotime()-exit_started<4);
        const int exit_code=reap_pty(master,child);
        if(command_running){server_done(server);until=monotime()+2;while(alive(process)&&monotime()<until)usleep(10000);CHECK(!alive(process));}
        else{kill(server,SIGKILL);waitpid(server,nullptr,0);}
        CHECK(exit_code==0);app_cleanup(&a);
    }
}
static void test_compact_approval(void){
    for(bool expand:{false,true}){
        App a=fresh();json_object_put(a.config);a.config=config("approval-preview","openai");
        J *write=args("review.txt");put(write,"content",str("hidden-preview-body"));put(write,"expected_sha256",nullptr);
        std::string reply=model_tool("write","write_file",write);const char *responses[]={reply.c_str()};pid_t server=fake_server(&a,responses,1);CHECK(!save_config(&a,a.config));
        int master=-1;pid_t child=forkpty(&master,nullptr,nullptr,nullptr);CHECK(child>=0);
        if(!child){execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
        const char *keys="1\n1\ncreate a file\n";CHECK(::write(master,keys,strlen(keys))==static_cast<ssize_t>(strlen(keys)));std::string output;
        CHECK(terminal_until(master,output,"[3] Show full operation [0] Cancel: "));CHECK(output.find("hidden-preview-body")==std::string::npos);CHECK(output.find("review.txt")!=std::string::npos);
        if(expand){CHECK(::write(master,"3\n",2)==2);CHECK(terminal_until(master,output,"hidden-preview-body"));CHECK(::write(master,"2\n",2)==2);CHECK(terminal_until(master,output,"Operation cancelled."));wait_for_chat_prompt(master,output,"Operation cancelled.");}
        leave_chat_and_exit(master);
        CHECK(reap_pty(master,child)==0);char path[PATH_MAX];CHECK(!path_suffix(path,a.root,"/review.txt"));CHECK(access(path,F_OK)!=0);server_done(server);app_cleanup(&a);
    }
}
static void type_terminal(int fd,std::string &output,const std::string &text){
    const int flags=fcntl(fd,F_GETFL);
    CHECK(flags>=0&&fcntl(fd,F_SETFL,flags|O_NONBLOCK)==0);
    size_t used=0;
    const double until=monotime()+12;
    while(used<text.size()&&monotime()<until){
        pollfd ready{fd,POLLIN|POLLOUT,0};
        int result=poll(&ready,1,100);
        if(result<0&&errno==EINTR)continue;
        CHECK(result>=0);
        if(ready.revents&POLLIN){
            char bytes[8192];
            ssize_t n=read(fd,bytes,sizeof bytes);
            if(n<0&&(errno==EAGAIN||errno==EINTR))continue;
            CHECK(n>0);
            output.append(bytes,static_cast<size_t>(n));
        }
        if(ready.revents&POLLOUT){
            size_t count=std::min(size_t{128},text.size()-used);
            ssize_t n=write(fd,text.data()+used,count);
            if(n<0&&(errno==EAGAIN||errno==EINTR))continue;
            CHECK(n>0);
            used+=static_cast<size_t>(n);
        }
    }
    CHECK(fcntl(fd,F_SETFL,flags)==0);
    CHECK(used==text.size());
}
static void test_large_chat_history(){
    App a=fresh();
    char id[33];
    id_string(id);
    a.conversation_id=id;
    CHECK(history_save(a,id,"Long conversation",a.config));
    J *message=obj();
    put(message,"role",str("user"));
    constexpr size_t payload_size=16001000;
    put(message,"content",str(std::string(payload_size,'x').c_str()));
    add(a.messages,message);
    history_checkpoint(a,0);
    const fs::path file=fs_path(a.config_dir)/"history"/(std::string(id)+".data.json");
    CHECK(fs::file_size(file)>32000000);
    JsonPtr reopened(history_context(a,id));
    CHECK(alen(reopened.get())==1);
    CHECK(json_object_get_string_len(get(at(reopened.get(),0),"content"))==payload_size);
    reopened.reset();
    reset_session(&a);
    J *next=obj();
    put(next,"role",str("user"));
    put(next,"content",str("continue"));
    add(a.messages,next);
    history_checkpoint(a,0);
    JsonPtr saved(history_read(a,id));
    CHECK(alen(get(saved.get(),"context"))==1);
    J *transcript=get(saved.get(),"transcript");
    CHECK(alen(transcript)==2);
    CHECK(json_object_get_string_len(get(at(transcript,0),"content"))==payload_size);
    CHECK(!strcmp(sget(at(transcript,1),"content"),"continue"));
    app_cleanup(&a);
}
static void test_chat_history_scroll(){
    App a=fresh();
    const char *id="11111111111111111111111111111111";
    CHECK(history_save(a,id,"Scrollable chat",a.config));
    a.conversation_id=id;
    std::string body="OLDEST_SCROLL_LINE\n";
    for(int i=0;i<55;i++)body+="History line "+std::to_string(i)+"\n";
    body+="NEWEST_SCROLL_LINE";
    J *message=obj();
    put(message,"role",str("assistant"));
    put(message,"content",str(body.c_str()));
    add(a.messages,message);
    history_checkpoint(a,0);

    int master=-1;
    winsize window{32,90,0,0};
    pid_t child=forkpty(&master,nullptr,nullptr,&window);
    CHECK(child>=0);
    if(!child){
        setenv("TERM","xterm-256color",1);
        setenv("NO_COLOR","1",1);
        setenv("DESK_NO_ARROW","1",1);
        setenv("INPUTRC","/dev/null",1);
        unsetenv("DESK_NO_COMPOSER");
        execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));
        _exit(127);
    }
    std::string output;
    CHECK(terminal_until(master,output,"Select a number:"));
    type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"Choose a conversation"));
    type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"\033[?1006h"));
    CHECK(output.find("NEWEST_SCROLL_LINE")!=std::string::npos);
    CHECK(output.find("OLDEST_SCROLL_LINE")==std::string::npos);
    CHECK(output.find("\033[1;89H│")!=std::string::npos);
    CHECK(output.find("\033[28;89H┃")!=std::string::npos);
    output.clear();
    for(int i=0;i<60;i++)type_terminal(master,output,"\033[<64;4;4M");
    CHECK(terminal_until(master,output,"OLDEST_SCROLL_LINE"));
    output.clear();
    for(int i=0;i<60;i++)type_terminal(master,output,"\033[<65;4;4M");
    CHECK(terminal_until(master,output,"NEWEST_SCROLL_LINE"));
    // Clicking and dragging the scrollbar jumps directly to top and bottom.
    output.clear();
    type_terminal(master,output,"\033[<0;89;1M");
    CHECK(terminal_until(master,output,"OLDEST_SCROLL_LINE"));
    CHECK(terminal_until(master,output,"\033[1;89H┃"));
    CHECK(terminal_until(master,output,"\033[28;89H│"));
    output.clear();
    type_terminal(master,output,"\033[<32;40;32M");
    CHECK(terminal_until(master,output,"NEWEST_SCROLL_LINE"));
    CHECK(terminal_until(master,output,"\033[28;89H┃"));
    output.clear();
    // Release outside the track ends capture; later motion cannot scroll.
    type_terminal(master,output,"\033[<0;40;32m");
    type_terminal(master,output,"\033[<32;89;1M");
    CHECK(output.find("OLDEST_SCROLL_LINE")==std::string::npos);
    // Grabbing inside the thumb must not jump before movement begins.
    type_terminal(master,output,"\033[<0;89;28M\033[<32;89;28M");
    CHECK(output.find("History line 26")==std::string::npos);
    type_terminal(master,output,"\033[<0;89;28m");
    type_terminal(master,output,"\033[5~\033[5~");
    CHECK(terminal_until(master,output,"OLDEST_SCROLL_LINE"));
    CHECK(terminal_until(master,output,"more · PgDn"));
    output.clear();
    type_terminal(master,output,"\033[6~\033[6~");
    CHECK(terminal_until(master,output,"NEWEST_SCROLL_LINE"));
    std::string full_rule="\033[29;1H\033[2K  ";
    for(int i=0;i<80;i++)full_rule+="─";
    CHECK(terminal_until(master,output,full_rule.c_str()));
    CHECK(output.substr(output.rfind("\033[29;1H\033[2K")).find("more · PgDn")==std::string::npos);
    leave_chat_and_exit(master);
    CHECK(reap_pty(master,child)==0);
    // Legacy native-selection settings must not disable scrollbar dragging.
    // Up/Down remain available for keyboard scrolling.
    child=forkpty(&master,nullptr,nullptr,&window);
    CHECK(child>=0);
    if(!child){
        setenv("TERM","xterm-256color",1);
        setenv("NO_COLOR","1",1);
        setenv("DESK_NO_ARROW","1",1);
        setenv("INPUTRC","/dev/null",1);
        setenv("DESK_NATIVE_MOUSE_SELECTION","1",1);
        unsetenv("DESK_NO_COMPOSER");
        execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));
        _exit(127);
    }
    output.clear();
    CHECK(terminal_until(master,output,"Select a number:"));
    type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"Choose a conversation"));
    type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"\033[?1007h"));
    CHECK(terminal_until(master,output,"\033[?1000h"));
    CHECK(output.find("OLDEST_SCROLL_LINE")==std::string::npos);
    output.clear();
    for(int i=0;i<60;i++)type_terminal(master,output,"\033[A");
    CHECK(terminal_until(master,output,"OLDEST_SCROLL_LINE"));
    output.clear();
    for(int i=0;i<60;i++)type_terminal(master,output,"\033[B");
    CHECK(terminal_until(master,output,"NEWEST_SCROLL_LINE"));
    leave_chat_and_exit(master);
    CHECK(reap_pty(master,child)==0);
    // Inline approval row: wheel scrolling reviews the diff/transcript above
    // the choices without shifting focus away from Cancel (choice 0).
    for(bool native_select:{false,true}){
        child=forkpty(&master,nullptr,nullptr,&window);
        CHECK(child>=0);
        if(!child){
            unsetenv("DESK_NO_ARROW");
            unsetenv("DESK_NO_COMPOSER");
            setenv("TERM","xterm-256color",1);
            setenv("NO_COLOR","1",1);
            if(native_select)setenv("DESK_NATIVE_MOUSE_SELECTION","1",1);
            else unsetenv("DESK_NATIVE_MOUSE_SELECTION");
            set_composer_layout(30,28,1);
            terminal_message(body+"\n");
            printf("\033[30;1H\033[2K");
            fflush(stdout);
            auto picked=terminal_choice({"Allow","Deny","Cancel"},0,30,{},true,true);
            reset_transcript();
            printf("\nINLINE_PICK=%d\n",picked.value_or(-9));
            fflush(stdout);
            _exit(0);
        }
        output.clear();
        CHECK(terminal_until(master,output,"❯ 0. Cancel"));
        CHECK(output.find("OLDEST_SCROLL_LINE")==std::string::npos);
        output.clear();
        if(native_select){for(int i=0;i<60;i++)type_terminal(master,output,"\033[A");}
        else{for(int i=0;i<60;i++)type_terminal(master,output,"\033[<64;4;4M");}
        CHECK(terminal_until(master,output,"OLDEST_SCROLL_LINE"));
        output.clear();
        type_terminal(master,output,"\n");
        CHECK(terminal_until(master,output,"INLINE_PICK=0"));
        CHECK(reap_pty(master,child)==0);
    }
    app_cleanup(&a);
}
// Earlier requests come back with Ctrl+P/Ctrl+N (and Alt+Up/Down); the draft
// typed before recalling is restored, and the footer shows context fill.
static void test_prompt_recall_and_context(){
    App a=fresh();
    json_object_put(a.config);a.config=config("recall","openai");
    const std::string reply=model_reply(nullptr,"RECALL_DONE");
    const char *responses[]={reply.c_str()};
    pid_t server=fake_server(&a,responses,1);
    CHECK(!save_config(&a,a.config));
    const char *id="22222222222222222222222222222222";
    CHECK(history_save(a,id,"Recall chat",a.config));
    a.conversation_id=id;
    for(const char *text:{"ALPHA_ONE_X","BRAVO_TWO_Y"}){
        J *user=obj();put(user,"role",str("user"));put(user,"content",str(text));add(a.messages,user);
        J *answer=obj();put(answer,"role",str("assistant"));put(answer,"content",str("ok"));add(a.messages,answer);
    }
    history_checkpoint(a,0);
    int master=-1;
    winsize window{30,100,0,0};
    pid_t child=forkpty(&master,nullptr,nullptr,&window);
    CHECK(child>=0);
    if(!child){
        setenv("TERM","xterm-256color",1);
        setenv("NO_COLOR","1",1);
        setenv("DESK_NO_ARROW","1",1);
        setenv("INPUTRC","/dev/null",1);
        unsetenv("DESK_NO_COMPOSER");
        execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));
        _exit(127);
    }
    std::string output;
    CHECK(terminal_until(master,output,"Select a number:"));
    type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"Choose a conversation"));
    type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"\033[?1006h"));
    type_terminal(master,output,"draft");
    output.clear();
    type_terminal(master,output,"\x10");
    CHECK(terminal_until(master,output,"BRAVO_TWO_Y"));
    output.clear();
    type_terminal(master,output,"\033[1;3A");
    CHECK(terminal_until(master,output,"ALPHA_ONE_X"));
    output.clear();
    type_terminal(master,output,"\x0e\x0e");
    CHECK(terminal_until(master,output,"draft"));
    // Clear the restored draft, recall the newest request and send it.
    type_terminal(master,output,std::string(5,'\x7f'));
    output.clear();
    type_terminal(master,output,"\x10\n");
    CHECK(terminal_until(master,output,"RECALL_DONE"));
    CHECK(terminal_until(master,output," · Context ~"));
    CHECK(terminal_until(master,output,"(est.)"));
    // Reopening a finished chat shows the saved reply once, not again from
    // the worker's raw output.
    output.clear();
    type_terminal(master,output,"\x04");
    CHECK(terminal_until(master,output,"Choose a conversation"));
    output.clear();
    type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"RECALL_DONE"));
    {
        double until=monotime()+0.6;
        while(monotime()<until){
            pollfd ready{master,POLLIN,0};
            if(poll(&ready,1,50)>0){char bytes[4096];ssize_t n=read(master,bytes,sizeof bytes);if(n>0)output.append(bytes,static_cast<size_t>(n));}
        }
    }
    size_t replies=0;
    for(size_t at_=output.find("RECALL_DONE");at_!=std::string::npos;at_=output.find("RECALL_DONE",at_+1))replies++;
    CHECK(replies==1);
    CHECK(output.find("Worked for")==std::string::npos);
    leave_chat_and_exit(master);
    CHECK(reap_pty(master,child)==0);
    server_done(server);
    JsonPtr request(capture(&a,0));
    J *messages=get(get(request.get(),"body"),"messages");
    CHECK(!strcmp(sget(at(messages,alen(messages)-1),"content"),"BRAVO_TWO_Y"));
    app_cleanup(&a);
}
static void test_stream_usage_and_tail_utf8(){
    // 1. display_utf8 holds an incomplete multi-byte suffix while streaming,
    //    then flushes it as U+FFFD once the worker settles (final=true).
    {
        size_t used=0;
        const std::string part1="前缀:\xE4\xB8";
        CHECK(display_utf8(part1,used,false)=="前缀:");
        CHECK(used==7);
        const std::string rest=part1.substr(used)+"\xAD!";
        size_t used2=0;
        CHECK(display_utf8(rest,used2,false)=="中!");
        CHECK(used2==rest.size());
        size_t used_final=0;
        CHECK(display_utf8(part1,used_final,true)=="前缀:\xEF\xBF\xBD");
        CHECK(used_final==part1.size());
        // Overlong / surrogate prefixes are rejected immediately even before final.
        size_t used_bad=0;
        CHECK(display_utf8(std::string_view("\xED\xA0",2),used_bad,false)=="\xEF\xBF\xBD\xEF\xBF\xBD");
        CHECK(used_bad==2);
    }
    // 2. Rejecting stream_options on one provider/model must not disable token
    //    accounting for other providers or other models in the same process.
    auto start_usage_server=[](bool reject_usage,int expected_requests,std::string &url){
        int fd=socket(AF_INET,SOCK_STREAM,0);
        CHECK(fd>=0);
        sockaddr_in addr{};
        addr.sin_family=AF_INET;
        addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        CHECK(!bind(fd,reinterpret_cast<sockaddr *>(&addr),sizeof addr));
        socklen_t len=sizeof addr;
        CHECK(!getsockname(fd,reinterpret_cast<sockaddr *>(&addr),&len));
        CHECK(!listen(fd,4));
        char buf[128];
        snprintf(buf,sizeof buf,"http://127.0.0.1:%d/v1",ntohs(addr.sin_port));
        url=buf;
        pid_t pid=fork();
        CHECK(pid>=0);
        if(!pid){
            alarm(12);
            for(int i=0;i<expected_requests;i++){
                int client=accept(fd,nullptr,nullptr);
                if(client<0)_exit(2);
                FILE *s=fdopen(client,"r+");
                if(!s)_exit(2);
                char *line=nullptr;size_t cap=0;long clen=0;
                while(getline(&line,&cap,s)>0){
                    if(!strncasecmp(line,"Content-Length:",15))clen=strtol(line+15,nullptr,10);
                    if(!strcmp(line,"\r\n")||!strcmp(line,"\n"))break;
                }
                free(line);
                std::string body(static_cast<size_t>(std::max(0L,clen)),'\0');
                if(clen>0&&fread(body.data(),1,body.size(),s)!=body.size())_exit(2);
                const bool has_opt=body.find("\"stream_options\"")!=std::string::npos;
                if(reject_usage&&has_opt){
                    const char *err_body="{\"error\":{\"message\":\"unknown field stream_options\"}}";
                    fprintf(s,"HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                            strlen(err_body),err_body);
                }else if(!reject_usage&&!has_opt){
                    const char *err_body="{\"error\":{\"message\":\"expected stream_options\"}}";
                    fprintf(s,"HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                            strlen(err_body),err_body);
                }else{
                    const char *sse=
                        "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"OK_USAGE\"}}]}\n\n"
                        "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}],\"usage\":{\"prompt_tokens\":25,\"completion_tokens\":17,\"total_tokens\":42}}\n\n"
                        "data: [DONE]\n\n";
                    fprintf(s,"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                            strlen(sse),sse);
                }
                fflush(s);
                fclose(s);
            }
            close(fd);
            _exit(0);
        }
        close(fd);
        return pid;
    };
    App a=fresh();
    J *user=obj();put(user,"role",str("user"));put(user,"content",str("hi"));add(a.messages,user);
    std::string url_strict,url_full;
    // Provider A: 1st call sends stream_options (400) + retries without (200);
    // 2nd call remembers and skips stream_options directly (1 request = 3 total).
    pid_t srv_strict=start_usage_server(true,3,url_strict);
    // Provider B (and a second model): must still send stream_options (2 requests).
    pid_t srv_full=start_usage_server(false,2,url_full);

    JsonPtr prof_a(config("prov-a","openai"));
    put(prof_a.get(),"base_url",str(url_strict.c_str()));
    put(prof_a.get(),"model",str("strict-model"));
    a.task_tokens=0;
    JsonPtr r1(api_complete(&a,prof_a.get(),a.messages,nullptr));
    CHECK(r1&&!strcmp(sget(r1.get(),"content"),"OK_USAGE"));
    JsonPtr r2(api_complete(&a,prof_a.get(),a.messages,nullptr));
    CHECK(r2&&!strcmp(sget(r2.get(),"content"),"OK_USAGE"));

    JsonPtr prof_b(config("prov-b","openai"));
    put(prof_b.get(),"base_url",str(url_full.c_str()));
    put(prof_b.get(),"model",str("strict-model"));
    a.task_tokens=0;
    JsonPtr r3(api_complete(&a,prof_b.get(),a.messages,nullptr));
    CHECK(r3&&!strcmp(sget(r3.get(),"content"),"OK_USAGE"));
    CHECK(a.task_tokens==42);

    JsonPtr prof_b2(config("prov-a","openai"));
    put(prof_b2.get(),"base_url",str(url_full.c_str()));
    put(prof_b2.get(),"model",str("other-model"));
    a.task_tokens=0;
    JsonPtr r4(api_complete(&a,prof_b2.get(),a.messages,nullptr));
    CHECK(r4&&!strcmp(sget(r4.get(),"content"),"OK_USAGE"));
    CHECK(a.task_tokens==42);

    JsonPtr usage(load_tokens(a));
    CHECK(model_tokens(usage.get(),prof_b.get())==42);
    server_done(srv_strict);
    server_done(srv_full);
    app_cleanup(&a);
}
static void test_chat_actions_layout(){
    App a=fresh();
    json_object_put(a.config);a.config=config("chat-layout","openai");
    CHECK(!save_config(&a,a.config));
    int master=-1;
    winsize window{12,50,0,0};
    pid_t child=forkpty(&master,nullptr,nullptr,&window);
    CHECK(child>=0);
    if(!child){
        setenv("TERM","xterm-256color",1);
        setenv("NO_COLOR","1",1);
        unsetenv("DESK_NO_ARROW");
        unsetenv("DESK_NO_COMPOSER");
        execl("./build/desk","desk","--lang","en","--workspace",a.root,"chat",static_cast<char *>(nullptr));
        _exit(127);
    }
    std::string output;
    CHECK(terminal_until(master,output,"❯ "));
    CHECK(terminal_until(master,output,"Type / for settings"));
    output.clear();
    type_terminal(master,output,"abc");
    CHECK(terminal_until(master,output,"abc"));
    CHECK(output.find("\033[K")!=std::string::npos);
    output.clear();
    type_terminal(master,output,"\x7f\x7f\x7f");
    CHECK(terminal_until(master,output,"Type / for settings"));
    output.clear();
    // A lone "/" waits for Enter: a pause (slow typing, an input method still
    // composing the next letters) must not open the menu over a command.
    auto settle=[&](double seconds){
        const double until=monotime()+seconds;
        while(monotime()<until){
            pollfd p{master,POLLIN,0};
            if(poll(&p,1,50)<=0)continue;
            char bytes[4096];
            const ssize_t n=read(master,bytes,sizeof bytes);
            if(n<0&&(errno==EAGAIN||errno==EINTR))continue;
            if(n<=0)break;
            output.append(bytes,static_cast<size_t>(n));
        }
    };
    type_terminal(master,output,"/");
    CHECK(terminal_until(master,output,"keep typing a command"));
    settle(0.6);
    CHECK(terminal_text(output).find("Back to chat")==std::string::npos);
    type_terminal(master,output,"undo");
    settle(0.4);
    CHECK(terminal_text(output).find("Back to chat")==std::string::npos);
    // Enter runs the slowly typed "/undo" itself: nothing to undo here.
    output.clear();
    type_terminal(master,output,"\r");
    CHECK(terminal_until(master,output,"No recorded file changes to undo"));
    CHECK(output.find("Back to chat")==std::string::npos);
    // "/" and Enter open the menu.
    output.clear();
    type_terminal(master,output,"/");
    CHECK(terminal_until(master,output,"keep typing a command"));
    output.clear();
    type_terminal(master,output,"\r");
    CHECK(terminal_until(master,output,"0. Back to chat"));
    CHECK(output.find("Chat actions")<output.find("❯ 1. Select model"));
    CHECK(output.find("2. Reasoning mode")<output.find("3. Approval mode"));
    CHECK(output.find("6. More settings")!=std::string::npos);
    CHECK(output.find("MCP servers")==std::string::npos);
    CHECK(output.find("Select a number:")==std::string::npos);

    output.clear();
    window.ws_row=8;window.ws_col=38;
    CHECK(!ioctl(master,TIOCSWINSZ,&window));
    CHECK(terminal_until(master,output,"❯ 1. Select model"));
    CHECK(output.find("\033[2J")==std::string::npos);
    output.clear();
    type_terminal(master,output,"\033[F");
    CHECK(terminal_until(master,output,"❯ 0. Back to chat"));
    output.clear();
    type_terminal(master,output,"\n");
    CHECK(terminal_until(master,output,"\033[?1006h"));

    output.clear();
    type_terminal(master,output,"\x04");
    CHECK(terminal_until(master,output,"0. Main menu"));
    // Ctrl+D in the conversation selector steps back to the main menu instead
    // of closing DeskCode, and Ctrl+D on the main menu stays put.
    output.clear();
    type_terminal(master,output,"\x04");
    CHECK(terminal_until(master,output,"0. Exit"));
    type_terminal(master,output,"\x04");
    usleep(80000);
    CHECK(kill(child,0)==0);
    output.clear();
    type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"0. Main menu"));
    output.clear();
    type_terminal(master,output,"0\n");
    CHECK(terminal_until(master,output,"0. Exit"));
    type_terminal(master,output,"0\n");
    CHECK(reap_pty(master,child)==0);
    app_cleanup(&a);
}
static void test_menu_navigation_and_resize(){
    int master=-1;
    winsize window{12,80,0,0};
    pid_t child=forkpty(&master,nullptr,nullptr,&window);
    CHECK(child>=0);
    if(!child){
        unsetenv("DESK_NO_ARROW");
        setenv("TERM","xterm-256color",1);
        setenv("NO_COLOR","1",1);
        termios before{},after{};
        if(tcgetattr(0,&before))_exit(2);
        std::vector<std::string> items;
        for(int i=1;i<=24;i++)items.push_back("Item "+std::to_string(i));
        items.back()+="\nunsafe\x1b[31m";
        items.emplace_back("Back");
        auto choice=terminal_choice(items,1,1);
        if(tcgetattr(0,&after))_exit(3);
        const tcflag_t user_lflags=ICANON|ECHO|ISIG|IEXTEN;
        printf("RESULT=%d RESTORED=%d\n",choice.value_or(-2),(before.c_lflag&user_lflags)==(after.c_lflag&user_lflags));
        fflush(stdout);
        _exit(0);
    }
    std::string output;
    CHECK(terminal_until(master,output,"❯ 1. Item 1"));
    output.clear();
    CHECK(write(master,"\x1b",1)==1);
    usleep(25000);
    CHECK(write(master,"[B",2)==2);
    CHECK(terminal_until(master,output,"❯ 2. Item 2"));
    window.ws_row=6;window.ws_col=35;
    output.clear();
    CHECK(!ioctl(master,TIOCSWINSZ,&window));
    CHECK(terminal_until(master,output,"❯ 2. Item 2"));
    CHECK(output.find("\033[5A")!=std::string::npos);
    output.clear();type_terminal(master,output,"\x1b[6~");
    CHECK(terminal_until(master,output,"❯ 7. Item 7"));
    output.clear();type_terminal(master,output,"\x1b[H");
    CHECK(terminal_until(master,output,"❯ 1. Item 1"));
    output.clear();type_terminal(master,output,"\x1b[F");
    CHECK(terminal_until(master,output,"❯ 0. Back"));
    CHECK(output.find("Item 24 unsafe [31m")!=std::string::npos);
    CHECK(output.find("unsafe\x1b[31m")==std::string::npos);
    output.clear();type_terminal(master,output,"12\n");
    CHECK(terminal_until(master,output,"RESULT=12 RESTORED=1"));
    CHECK(reap_pty(master,child)==0);
}
static void test_persistent_conversations(){
    App a=fresh();
    json_object_put(a.config);a.config=config("saved-chat","openai");
    std::string first=model_reply(nullptr,"PERSISTED_REPLY");
    std::string second=model_reply(nullptr,"RESUMED_REPLY");
    const char *responses[]={first.c_str(),second.c_str()};
    pid_t server=fake_server(&a,responses,2);
    CHECK(!save_config(&a,a.config));
    auto launch=[&](int &master){
        pid_t child=forkpty(&master,nullptr,nullptr,nullptr);
        CHECK(child>=0);
        if(!child){
            setenv("DESK_NO_ARROW","1",1);
            setenv("TERM","xterm-256color",1);
            unsetenv("NO_COLOR");
            execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));
            _exit(127);
        }
        return child;
    };
    auto close_app=[&](int &master,pid_t child,std::string &output){
        output.clear();type_terminal(master,output,"0\n");
        CHECK(terminal_until(master,output,"\033[38;5;247m  [1]\033[0m\033[38;5;111m Start chat"));
        type_terminal(master,output,"0\n");
        CHECK(reap_pty(master,child)==0);
    };
    int master=-1;pid_t child=launch(master);std::string output;
    type_terminal(master,output,"1\n1\npersist my work\n");
    CHECK(terminal_until(master,output,"\033[97m●\033[0m PERSISTED_REPLY"));
    wait_for_chat_prompt(master,output,"PERSISTED_REPLY");
    output.clear();type_terminal(master,output,"\x04");
    CHECK(terminal_until(master,output,"Choose a conversation"));
    type_terminal(master,output,"3\n1\nSaved title\n");
    CHECK(terminal_until(master,output,"\033[38;5;247m1.\033[0m Saved title"));
    close_app(master,child,output);
    JsonPtr list(history_list(a));CHECK(alen(list.get())==1);
    std::string id=sget(at(list.get(),0),"id");
    JsonPtr saved(history_read(a,id));
    CHECK(alen(get(saved.get(),"context"))==2);
    CHECK(std::string(json_object_to_json_string(saved.get())).find("fake-test-key")==std::string::npos);
    child=launch(master);output.clear();
    type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"\033[38;5;247m1.\033[0m Saved title"));
    output.clear();type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"\033[97m●\033[0m PERSISTED_REPLY"));
    type_terminal(master,output,"continue that work\n");
    CHECK(terminal_until(master,output,"RESUMED_REPLY"));
    wait_for_chat_prompt(master,output,"RESUMED_REPLY");
    output.clear();type_terminal(master,output,"\x04");
    CHECK(terminal_until(master,output,"Choose a conversation"));
    type_terminal(master,output,"4\n1\n1\n");
    CHECK(terminal_until(master,output,"No conversations yet."));
    close_app(master,child,output);
    list.reset(history_list(a));CHECK(alen(list.get())==0);
    saved.reset(history_read(a,id));CHECK(!saved);
    child=launch(master);output.clear();type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"No conversations yet."));
    CHECK(output.find("Saved title")==std::string::npos);
    close_app(master,child,output);
    server_done(server);
    JsonPtr request(capture(&a,1));J *messages=get(get(request.get(),"body"),"messages");
    CHECK(alen(messages)==3);
    CHECK(!strcmp(sget(at(messages,0),"content"),"persist my work"));
    app_cleanup(&a);
}
static void test_guided_approval(){
    App a=fresh();
    json_object_put(a.config);
    a.config=config("guided-approval","openai");
    J *write=args("guided.txt");
    put(write,"content",str("review-before-allow"));
    put(write,"expected_sha256",nullptr);
    std::string edit=model_tool("write","write_file",write);
    std::string done=model_reply(nullptr,"GUIDED_EDIT_DONE");
    std::string follow=model_reply(nullptr,"DRAFT_RECEIVED");
    const char *responses[]={edit.c_str(),done.c_str(),follow.c_str()};
    pid_t server=fake_server(&a,responses,3,200,700);
    CHECK(!save_config(&a,a.config));
    int master=-1;
    winsize window{30,100,0,0};
    pid_t child=forkpty(&master,nullptr,nullptr,&window);
    CHECK(child>=0);
    if(!child){
        unsetenv("DESK_NO_ARROW");
        setenv("TERM","xterm-256color",1);
        setenv("NO_COLOR","1",1);
        execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));
        _exit(127);
    }
    std::string output;
    CHECK(terminal_until(master,output,"❯ 1. Start chat"));
    type_terminal(master,output,"1\n1\nwrite the file\n");
    CHECK(terminal_until(master,output,"Thinking..."));
    output.clear();
    type_terminal(master,output,"next draft");
    CHECK(terminal_until(master,output,"❯ 0. Cancel"));
    std::string path=std::string(a.root)+"/guided.txt";
    CHECK(access(path.c_str(),F_OK)!=0);
    output.clear();
    type_terminal(master,output,"\x1b[A\n");
    CHECK(terminal_until(master,output,"review-before-allow"));
    CHECK(terminal_until(master,output,"❯ 0. Cancel"));
    CHECK(access(path.c_str(),F_OK)!=0);
    output.clear();
    type_terminal(master,output,"\x1b[A\x1b[A\x1b[A\n");
    CHECK(terminal_until(master,output,"GUIDED_EDIT_DONE"));
    CHECK(terminal_until(master,output,"next draft"));
    output.clear();
    type_terminal(master,output,"\n");
    CHECK(terminal_until(master,output,"DRAFT_RECEIVED"));
    wait_for_chat_prompt(master,output,"DRAFT_RECEIVED");
    output.clear();
    type_terminal(master,output,"draft kept");
    type_terminal(master,output,"\x1bOR");
    CHECK(terminal_until(master,output,"❯ 1. Off"));
    output.clear();type_terminal(master,output,"5\n");
    CHECK(terminal_until(master,output,"Reasoning: High"));
    CHECK(terminal_until(master,output,"draft kept"));
    type_terminal(master,output,std::string(10,'\x7f'));
    type_terminal(master,output,"\x1bOQ");
    CHECK(terminal_until(master,output,"model-test (openai)"));
    output.clear();type_terminal(master,output,"0\n");
    CHECK(terminal_until(master,output,"❯ "));
    type_terminal(master,output,"/\r");
    CHECK(terminal_until(master,output,"❯ 1. Select model"));
    output.clear();
    type_terminal(master,output,"\x1b");
    CHECK(terminal_until(master,output,"❯ "));
    CHECK(output.find("Select a number:")==std::string::npos);
    output.clear();
    type_terminal(master,output,"\x04");
    CHECK(terminal_until(master,output,"0. Main menu"));
    output.clear();
    type_terminal(master,output,"0\n");
    CHECK(terminal_until(master,output,"❯ 1. Start chat"));
    type_terminal(master,output,"0\n");
    CHECK(reap_pty(master,child)==0);
    server_done(server);
    JsonPtr request(capture(&a,2));
    J *messages=get(get(request.get(),"body"),"messages");
    CHECK(!strcmp(sget(at(messages,alen(messages)-1),"content"),"next draft"));
    app_cleanup(&a);
}
static void test_line_editing(void){
    App a=fresh();json_object_put(a.config);a.config=config("line-edit","openai");
    std::vector<std::pair<std::string,std::string>> cases={
        {"你好😀"+std::string(3,'\x7f')+"hi","hi"},
        {"ab中cd\x1b[D\x1b[D\x7f\x1b[3~文\x05\x7f\x01首","首ab文"},
        {std::string(400,'x')+"测试😀"+std::string(403,'\x7f')+"erase-ok","erase-ok"},
        {std::string(5000,'z'),std::string(5000,'z')},
        {std::string(5000,'z')+std::string(5000,'\x7f')+"clean","clean"},
        {"\x1b[200~多行\n内容\x1b[201~","多行\n内容"}
    };
    std::vector<std::string> replies;std::vector<const char *> responses;
    for(size_t i=0;i<cases.size();i++)replies.push_back(model_reply(nullptr,("EDIT_DONE_"+std::to_string(i)).c_str()));
    for(auto &reply:replies)responses.push_back(reply.c_str());
    pid_t server=fake_server(&a,responses.data(),static_cast<int>(responses.size()));CHECK(!save_config(&a,a.config));
    int master=-1;struct winsize window{12,24,0,0};pid_t child=forkpty(&master,nullptr,nullptr,&window);CHECK(child>=0);
    if(!child){
        setenv("TERM","xterm-256color",1);
        setenv("NO_COLOR","1",1);setenv("INPUTRC","/dev/null",1);struct termios mode{};if(!tcgetattr(STDIN_FILENO,&mode)){mode.c_iflag&=~IUTF8;tcsetattr(STDIN_FILENO,TCSANOW,&mode);}
        execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);
    }
        std::string output;CHECK(write(master,"1\n1\n",4)==4);CHECK(terminal_until(master,output,"Approval: Ask for approval\r\n❯ "));
    for(size_t i=0;i<cases.size();i++){
        output.clear();type_terminal(master,output,cases[i].first+"\n");std::string done="EDIT_DONE_"+std::to_string(i);CHECK(terminal_until(master,output,done.c_str()));wait_for_chat_prompt(master,output,done.c_str());
        JsonPtr request(capture(&a,static_cast<int>(i)));J *messages=get(get(request.get(),"body"),"messages");CHECK(cases[i].second==sget(at(messages,alen(messages)-1),"content"));CHECK(valid_utf8(sget(at(messages,alen(messages)-1),"content")));
    }
    leave_chat_and_exit(master);CHECK(reap_pty(master,child)==0);server_done(server);app_cleanup(&a);
}
static void test_queued_editing(void){
    App a=fresh();json_object_put(a.config);a.config=config("queued-edit","openai");
    std::string first=model_tool("run","run_shell",command("sleep .4")),second=model_reply(nullptr,"PRETYPE_DONE"),third=model_reply(nullptr,"QUEUED_DONE");const char *responses[]={first.c_str(),second.c_str(),third.c_str()};pid_t server=fake_server(&a,responses,3);CHECK(!save_config(&a,a.config));
    int master=-1;struct winsize window{24,80,0,0};pid_t child=forkpty(&master,nullptr,nullptr,&window);CHECK(child>=0);
    if(!child){setenv("TERM","xterm-256color",1);
        setenv("NO_COLOR","1",1);setenv("INPUTRC","/dev/null",1);execl("./build/desk","desk","--lang","en","--yes","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
    CHECK(write(master,"1\n1\nfirst\n",10)==10);std::string output;CHECK(terminal_until(master,output,"Running a command..."));
    std::string queued="排队😀\x7f下一句\n";type_terminal(master,output,queued);CHECK(terminal_until(master,output,"Queued. This will run after the current operation."));CHECK(terminal_until(master,output,"QUEUED_DONE"));wait_for_chat_prompt(master,output,"QUEUED_DONE");
    JsonPtr request(capture(&a,2));J *messages=get(get(request.get(),"body"),"messages");CHECK(!strcmp(sget(at(messages,alen(messages)-1),"content"),"排队下一句"));
    leave_chat_and_exit(master);CHECK(reap_pty(master,child)==0);server_done(server);app_cleanup(&a);
}
static void test_conversation_picker(void){
    App a=fresh();json_object_put(a.config);a.config=config("conversation-picker","openai");
    const std::string first="请帮我整理比赛资料。后续说明",second="Draft a demo video",follow="Continue the notes",third="Write a release checklist";
    std::vector<std::string> replies={model_reply(nullptr,"REPLY_ONE"),model_reply(nullptr,"REPLY_TWO"),model_reply(nullptr,"REPLY_RESUMED"),model_reply(nullptr,"REPLY_FRESH")};
    replies[0].insert(replies[0].size()-1,",\"usage\":{\"total_tokens\":12}");
    replies[1].insert(replies[1].size()-1,",\"usage\":{\"total_tokens\":18}");
    const char *responses[]={replies[0].c_str(),replies[1].c_str(),replies[2].c_str(),replies[3].c_str()};
    pid_t server=fake_server(&a,responses,4);CHECK(!save_config(&a,a.config));
    JsonPtr alternate(copy(a.config));put(alternate.get(),"profile",str("alternate"));put(alternate.get(),"model",str("alternate-model"));
    CHECK(!save_config(&a,alternate.get()));CHECK(!activate(&a,"conversation-picker"));
    char state_path[PATH_MAX];CHECK(!path_suffix(state_path,a.root,"/private-state"));
    int master=-1;pid_t child=forkpty(&master,nullptr,nullptr,nullptr);CHECK(child>=0);
    if(!child){
        setenv("XDG_STATE_HOME",state_path,1);
        execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);
    }
    std::string output;
    CHECK(terminal_until(master,output,"[1] Start chat"));
    CHECK(output.find("Imported models")!=std::string::npos);
    CHECK(output.find("2. alternate-model · 0 Token")!=std::string::npos);
    CHECK(output.find("1. model-test · 0 Token")!=std::string::npos&&output.find(" · Current")==std::string::npos);
    type_terminal(master,output,"1\n1\n"+first+"\n");CHECK(terminal_until(master,output,"REPLY_ONE"));wait_for_chat_prompt(master,output,"REPLY_ONE");
    CHECK(write(master,"\x04",1)==1);output.clear();
    CHECK(terminal_until(master,output,"1. 整理比赛资料"));CHECK(terminal_until(master,output,"Select a number:"));
    output.clear();type_terminal(master,output,"3\n2\n1\n我的比赛笔记\n");
    CHECK(terminal_until(master,output,"1. 我的比赛笔记"));
    output.clear();type_terminal(master,output,"0\n2\n3\n2\n1\n2\n1\n1\n2\n"+second+"\n");CHECK(terminal_until(master,output,"REPLY_TWO"));wait_for_chat_prompt(master,output,"REPLY_TWO");
    CHECK(write(master,"\x04",1)==1);output.clear();
    CHECK(terminal_until(master,output,"1. Draft a demo video"));
    CHECK(terminal_until(master,output,"[4] Rename conversation"));
    CHECK(output.find("1. Draft a demo video")<output.find("2. 我的比赛笔记"));
    CHECK(output.find("2. 我的比赛笔记")<output.find("[4] Rename conversation"));
    output.clear();type_terminal(master,output,"5\n1\n0\n");
    CHECK(terminal_until(master,output,"[1] Confirm deletion"));
    CHECK(terminal_until(master,output,"1. Draft a demo video"));
    output.clear();type_terminal(master,output,"5\n1\n1\n");
    CHECK(terminal_until(master,output,"Choose a conversation"));
    auto after_delete=output.substr(output.find("Choose a conversation"));
    CHECK(terminal_until(master,after_delete,"Select a number:"));
    CHECK(after_delete.find("Draft a demo video")==std::string::npos);
    CHECK(after_delete.find("1. 我的比赛笔记")!=std::string::npos);
    output.clear();type_terminal(master,output,"1\n"+follow+"\n");
    CHECK(terminal_until(master,output,"Conversation: 我的比赛笔记"));CHECK(terminal_until(master,output,"REPLY_RESUMED"));
    output.clear();type_terminal(master,output,"/\n4\n"+third+"\n");CHECK(terminal_until(master,output,"REPLY_FRESH"));wait_for_chat_prompt(master,output,"REPLY_FRESH");
    leave_chat_and_exit(master);
    CHECK(reap_pty(master,child)==0);
    server_done(server);CHECK(access(state_path,F_OK)!=0);
    for(int i=0;i<4;i++){
        JsonPtr request(capture(&a,i));J *body=get(request.get(),"body"),*messages=get(body,"messages");
        CHECK(!get(body,"system"));CHECK(alen(messages)==(i==2?3u:1u));
        CHECK(!strcmp(sget(body,"model"),i%2?"alternate-model":"model-test"));
        const std::string expected[]={first,second,follow,third};
        CHECK(expected[i]==sget(at(messages,alen(messages)-1),"content"));
        if(i==2)CHECK(first==sget(at(messages,0),"content"));
    }
    child=forkpty(&master,nullptr,nullptr,nullptr);CHECK(child>=0);
    if(!child){execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
    output.clear();
    CHECK(terminal_until(master,output,"[1] Start chat"));
    CHECK(output.find("1. alternate-model · 18 Token")!=std::string::npos);
    CHECK(output.find("2. model-test · 12 Token")!=std::string::npos);
    CHECK(write(master,"1\n",2)==2);
    CHECK(terminal_until(master,output,"Choose a conversation"));
    auto tail=output.substr(output.find("Choose a conversation"));
    CHECK(terminal_until(master,tail,"Select a number:"));CHECK(tail.find("我的比赛笔记")!=std::string::npos);
    CHECK(write(master,"\x04",1)==1);CHECK(reap_pty(master,child)==0);
    app_cleanup(&a);
}

static void test_thinking_timer(){
    // Exercise the foreground renderer and the activity row in a pinned chat.
    for(bool interactive:{false,true}){
        App a=fresh();json_object_put(a.config);a.config=config("thinking-timer","openai");
        std::string path=std::string(a.root)+"/note.txt";CHECK(!atomic_file(path.c_str(),"hello",5,0600));
        const auto first=interactive?model_reply(nullptr,"TIMER_FIRST_DONE"):model_tool("read","read_file",args("note.txt"));
        const auto second=model_reply(nullptr,"TIMER_SECOND_DONE");
        const char *responses[]={first.c_str(),second.c_str()};
        pid_t server=fake_server(&a,responses,2,200,2800);CHECK(!save_config(&a,a.config));
        int master=-1;struct winsize window{40,110,0,0};pid_t child=forkpty(&master,nullptr,nullptr,&window);CHECK(child>=0);
        if(!child){
            setenv("TERM","xterm-256color",1);setenv("NO_COLOR","1",1);
            if(interactive)unsetenv("DESK_NO_COMPOSER");
            if(interactive)execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));
            else execl("./build/desk","desk","--lang","en","--yes","--workspace",a.root,"First timed request",static_cast<char *>(nullptr));
            _exit(127);
        }
        std::string output;
        if(interactive){
            CHECK(terminal_until(master,output,"Select a number:"));
            CHECK(output.find("    [1] Start chat\r\n\r\n    [2] Select model")!=std::string::npos);
            CHECK(output.find("Conversation activity")==std::string::npos);
            type_terminal(master,output,"1\n1\n");
            CHECK(terminal_until(master,output,"\033[40;1H\033[2K  Reasoning: Default · Approval: Ask for approval"));
            type_terminal(master,output,"First timed request\n");
        }
        CHECK(terminal_until(master,output,"Thinking... 0s"));
        CHECK(terminal_until(master,output,"Thinking... 1s"));
        if(interactive){
            const auto thinking=output.find("Thinking... 1s");
            const auto cursor=output.rfind(";1H\033[2K",thinking);
            CHECK(cursor!=std::string::npos);
            const auto escape=output.rfind("\033[",cursor);
            CHECK(escape!=std::string::npos);
            const int row=std::stoi(output.substr(escape+2,cursor-escape-2));
            CHECK(row>=1&&row<=36);
            CHECK(output.find("● First timed request")<thinking);
            CHECK(output.find("Thinking... 1s · Reasoning:")==std::string::npos);
            type_terminal(master,output,"secondx\x7f");
            CHECK(terminal_until(master,output,"Thinking... 2s"));
            CHECK(terminal_until(master,output,"● TIMER_FIRST_DONE"));
            output.clear();type_terminal(master,output,"\n");
        }else{
            CHECK(terminal_until(master,output,"Reading files..."));
            output.erase(0,output.find("Reading files..."));
        }
        CHECK(terminal_until(master,output,"Thinking... 0s"));
        CHECK(terminal_until(master,output,"Thinking... 1s"));
        CHECK(terminal_until(master,output,"TIMER_SECOND_DONE"));
        if(interactive)leave_chat_and_exit(master);
        CHECK(reap_pty(master,child)==0);server_done(server);
        JsonPtr request(capture(&a,1));J *messages=get(get(request.get(),"body"),"messages");
        CHECK(!strcmp(sget(at(messages,0),"content"),"First timed request"));
        if(interactive)CHECK(!strcmp(sget(at(messages,alen(messages)-1),"content"),"second"));
        CHECK(std::string(json_object_to_json_string(messages)).find("Thinking...")==std::string::npos);
        app_cleanup(&a);
    }
}
static void test_background_conversations(){
    App a=fresh();json_object_put(a.config);a.config=config("background-conversations","openai");
    const std::string first=model_reply(nullptr,"FIRST_DONE"),second=model_reply(nullptr,"SECOND_DONE"),follow=model_reply(nullptr,"FOLLOW_DONE");
    const char *responses[]={first.c_str(),second.c_str(),follow.c_str()};
    pid_t server=fake_server(&a,responses,3,200,1000);CHECK(!save_config(&a,a.config));
    int master=-1;struct winsize window{24,80,0,0};pid_t child=forkpty(&master,nullptr,nullptr,&window);CHECK(child>=0);
    if(!child){
        setenv("TERM","xterm-256color",1);
        setenv("NO_COLOR","1",1);
        execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);
    }
    std::string output;
    CHECK(terminal_until(master,output,"[1] Start chat"));
    CHECK(output.find("Conversation activity")==std::string::npos);
    CHECK(output.find("\033[?1049h")!=std::string::npos);
    type_terminal(master,output,"1\n1\nFirst conversation\n");
    CHECK(terminal_until(master,output,"Thinking..."));
    CHECK(output.find("Running · First conversation")==std::string::npos);
    output.clear();CHECK(write(master,"\x04",1)==1);
    CHECK(terminal_until(master,output,"[2] New conversation"));
    CHECK(terminal_until(master,output,"Running · First conversation"));
    output.clear();type_terminal(master,output,"0\n");
    CHECK(terminal_until(master,output,"[1] Start chat"));
    CHECK(kill(child,0)==0);
    CHECK(output.find("Conversation activity")==std::string::npos);
    output.clear();type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"[2] New conversation"));
    output.clear();type_terminal(master,output,"2\nSecond conversation\n");
    CHECK(terminal_until(master,output,"Thinking..."));
    CHECK(output.find("Conversation activity")==std::string::npos);
    CHECK(terminal_until(master,output,"SECOND_DONE"));
    CHECK(output.find("FIRST_DONE")==std::string::npos);
    output.clear();CHECK(write(master,"\x04",1)==1);
    CHECK(terminal_until(master,output,"2. First conversation"));
    type_terminal(master,output,"2\n");
    CHECK(terminal_until(master,output,"FIRST_DONE"));
    type_terminal(master,output,"Continue first\n");
    CHECK(terminal_until(master,output,"FOLLOW_DONE"));
    output.clear();CHECK(write(master,"\x04",1)==1);
    CHECK(terminal_until(master,output,"[0] Main menu"));
    output.clear();type_terminal(master,output,"0\n");
    CHECK(terminal_until(master,output,"[1] Start chat"));
    CHECK(output.find("\033[?1049l")==std::string::npos);
    CHECK(output.substr(output.rfind("[1] Start chat")).find("Conversation activity")==std::string::npos);
    CHECK(write(master,"0\n",2)==2);
    CHECK(reap_pty(master,child)==0);server_done(server);
    for(int i=0;i<3;i++){
        JsonPtr request(capture(&a,i));J *messages=get(get(request.get(),"body"),"messages");
        CHECK(alen(messages)==(i==2?3u:1u));
        CHECK(!strcmp(sget(at(messages,0),"content"),i==1?"Second conversation":"First conversation"));
    }
    app_cleanup(&a);
}
static void test_picker_approval_status(){
    App a=fresh();json_object_put(a.config);a.config=config("picker-approval","openai");
    J *write=args("reviewed.txt");put(write,"content",str("approved"));put(write,"expected_sha256",nullptr);
    const auto action=model_tool("write","write_file",write),other=model_reply(nullptr,"OTHER_FINISHED"),done=model_reply(nullptr,"CHECKED_FILE");
    const char *responses[]={action.c_str(),other.c_str(),done.c_str()};
    pid_t server=fake_server(&a,responses,3,200,1200);CHECK(!save_config(&a,a.config));
    int master=-1;struct winsize window{30,110,0,0};pid_t child=forkpty(&master,nullptr,nullptr,&window);CHECK(child>=0);
    if(!child){setenv("TERM","xterm-256color",1);unsetenv("NO_COLOR");execl("./build/desk","desk","--lang","zh","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
    std::string output;type_terminal(master,output,"1\n1\n创建文件\n");
    CHECK(terminal_until(master,output,"正在思考…"));
    output.clear();CHECK(::write(master,"\x04",1)==1);
    CHECK(terminal_until(master,output,"选择对话"));
    CHECK(terminal_until(master,output,"待审批：1"));
    CHECK(terminal_until(master,output,"[1] 等待审批 · 创建文件"));
    CHECK(output.find("\033[38;5;179m")!=std::string::npos); // warning tone
    const auto path=std::string(a.root)+"/reviewed.txt";CHECK(access(path.c_str(),F_OK)!=0);
    // A second conversation changes selector numbers, but approvals stay first.
    output.clear();type_terminal(master,output,"2\n另一任务\n");
    CHECK(terminal_until(master,output,"正在思考…"));
    CHECK(output.find("对话运行状态")==std::string::npos);
    output.clear();CHECK(::write(master,"\x04",1)==1);
    CHECK(terminal_until(master,output,"\033[38;5;247m1.\033[0m 另一任务"));
    CHECK(terminal_until(master,output,"\033[38;5;247m2.\033[0m 创建文件"));
    CHECK(terminal_until(master,output,"\033[2;1H\033[2K\033[1m\033[38;5;179m[2] 等待审批 · 创建文件"));
    output.clear();type_terminal(master,output,"2\n");
    CHECK(terminal_until(master,output,"[3] 查看完整操作 [0] 取消："));
    CHECK(access(path.c_str(),F_OK)!=0); // Choosing a chat never approves its operation.
    output.clear();type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"正在思考…"));
    CHECK(output.find("对话运行状态")==std::string::npos);
    output.clear();CHECK(::write(master,"\x04",1)==1);
    CHECK(terminal_until(master,output,"选择对话"));
    CHECK(terminal_until(master,output,"[1] 已完成 · 创建文件"));
    CHECK(terminal_until(master,output,"[2] 已完成 · 另一任务"));
    CHECK(output.find("CHECKED_FILE")==std::string::npos);
    CHECK(output.find("fake-test-key")==std::string::npos);
    output.clear();type_terminal(master,output,"0\n");CHECK(terminal_until(master,output,"\033[38;5;247m  [1]\033[0m\033[38;5;111m 开始对话"));
    CHECK(output.find("对话运行状态")==std::string::npos);CHECK(::write(master,"0\n",2)==2);
    CHECK(reap_pty(master,child)==0);
    server_done(server);char *content=read_bytes(path.c_str(),100,nullptr);CHECK(content&&!strcmp(content,"approved"));free(content);app_cleanup(&a);
}
static void test_picker_failed_status(){
    App a=fresh();json_object_put(a.config);a.config=config("picker-failure","openai");
    const char *responses[]={"{\"error\":{\"message\":\"fixture rejection\"}}"};
    pid_t server=fake_server(&a,responses,1,400,1200);CHECK(!save_config(&a,a.config));
    int master=-1;struct winsize window{24,80,0,0};pid_t child=forkpty(&master,nullptr,nullptr,&window);CHECK(child>=0);
    if(!child){setenv("TERM","xterm-256color",1);setenv("NO_COLOR","1",1);execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
    std::string output;type_terminal(master,output,"1\n1\nRejected task\n");CHECK(terminal_until(master,output,"Thinking..."));
    output.clear();CHECK(write(master,"\x04",1)==1);CHECK(terminal_until(master,output,"Choose a conversation"));
    CHECK(terminal_until(master,output,"[1] Failed · Rejected task"));
    output.clear();type_terminal(master,output,"0\n");CHECK(terminal_until(master,output,"[1] Start chat"));CHECK(write(master,"0\n",2)==2);
    CHECK(reap_pty(master,child)==0);server_done(server);app_cleanup(&a);
}
static void test_member_basics(){
    CHECK(member_name_valid("Reviewer")&&member_name_valid("架构评审")&&member_name_valid("qa-2_x"));
    CHECK(!member_name_valid("")&&!member_name_valid("two words")&&!member_name_valid("a@b")&&!member_name_valid("DeskCode")&&!member_name_valid("deskcode"));
    CHECK(!member_name_valid("这个名字一共有二十五个字这个名字一共有二十五个字吧"));
    CHECK(member_permission_valid("chat")&&member_permission_valid("read")&&member_permission_valid("write")&&!member_permission_valid("all"));
    std::vector<MemberDef> roster(3);
    roster[0].id="m1";roster[0].name="评审";
    roster[1].id="m2";roster[1].name="评审组";
    roster[2].id="m3";roster[2].name="QA";
    // The longest name wins; order is first appearance; addresses are not mentions.
    Mentions named=parse_mentions("@qa 看下，@评审组：也看看。mail a@QA.com @评审，再来 @DeskCode",roster);
    CHECK(named.main&&named.members==std::vector<std::string>({"m3","m2","m1"}));
    // Chinese needs no space after a name; a Latin name must not run on.
    CHECK(parse_mentions("@评审看一下",roster).members==std::vector<std::string>({"m1"}));
    CHECK(parse_mentions("@QA看看 @qa-team @QAteam",roster).members==std::vector<std::string>({"m3"}));
    CHECK(parse_mentions("@QAteam @qa_x",roster).members.empty());
    CHECK(parse_mentions("@DeskCode看看",roster).main&&!parse_mentions("@DeskCoder",roster).main);
    CHECK(parse_mentions("nobody",roster).members.empty()&&!parse_mentions("@Desk",roster).main);
    CHECK(review_verdict("结论：通过\n看过了")=="pass"&&review_verdict("**结论：需要修改**\n1. x")=="changes"&&review_verdict("## 结论: 不通过")=="changes");
    CHECK(review_verdict("\n> Verdict: pass")=="pass"&&review_verdict("verdict - changes needed")=="changes"&&review_verdict("Verdict: No changes needed")=="pass");
    CHECK(review_verdict("看起来没问题").empty()&&review_verdict("").empty()&&review_verdict("结论如下").empty());
    // Notes carry a member's words to the main AI and back to the transcript.
    MemberReply reply;
    reply.text="看起来没问题";
    reply.tools="读取 a.py";
    JsonPtr note(member_note(roster[0],reply));
    CHECK(!strcmp(sget(note.get(),"role"),"user")&&!strcmp(sget(note.get(),"_member"),"m1")&&member_note_text(note.get())=="看起来没问题");
    CHECK(strstr(sget(note.get(),"content"),"看起来没问题")&&strstr(sget(note.get(),"content"),"读取 a.py"));
    JsonPtr messages(json_tokener_parse(R"([
        {"role":"user","content":"请修复 a.py","_turn":"t1"},
        {"role":"assistant","content":"我来看看","tool_calls":[{"id":"c1","type":"function","function":{"name":"read_file","arguments":"{\"path\":\"a.py\"}"}}]},
        {"role":"tool","tool_call_id":"c1","content":"{\"ok\":false,\"error\":\"missing\"}"},
        {"role":"assistant","content":"修好了"}
    ])"));
    add(messages.get(),note.release());
    const std::string text=member_transcript(messages.get(),100000);
    CHECK(text.find("请修复 a.py")!=std::string::npos&&text.find("[DeskCode] 我来看看")!=std::string::npos&&text.find("a.py")!=std::string::npos);
    CHECK(text.find("[评审] 看起来没问题")!=std::string::npos&&text.find("missing")==std::string::npos);
    // Too long: the first request stays, then the latest entries.
    const std::string cut=member_transcript(messages.get(),130);
    CHECK(cut.find("请修复 a.py")!=std::string::npos&&cut.find("看起来没问题")!=std::string::npos&&cut.find("我来看看")==std::string::npos);
    JsonPtr entries(session_events::transcript_entries(messages.get(),100));
    J *last=at(entries.get(),alen(entries.get())-1);
    CHECK(!strcmp(sget(last,"role"),"assistant")&&!strcmp(sget(last,"author"),"m1")&&!strcmp(sget(last,"author_name"),"评审")&&!strcmp(sget(last,"text"),"看起来没问题"));
}
static void test_context_for_model(){
    JsonPtr messages(json_tokener_parse(R"([
        {"role":"user","content":"read it","_turn":"t1"},
        {"role":"assistant","content":null,"tool_calls":[{"id":"functions.read_file:0","type":"function","function":{"name":"read_file","arguments":"{}"}}],
         "_anthropic_content":[{"type":"thinking","thinking":"secret plan","signature":"sig-1"}]},
        {"role":"tool","tool_call_id":"functions.read_file:0","content":"{\"ok\":true}"},
        {"role":"assistant","content":"again","tool_calls":[{"id":"functions.read_file:0","type":"function","function":{"name":"read_file","arguments":"{}"}},
                                                             {"id":"toolu_01ABCdef-_","type":"function","function":{"name":"list_files","arguments":"{}"}}]},
        {"role":"tool","tool_call_id":"functions.read_file:0","content":"{}"},
        {"role":"tool","tool_call_id":"toolu_01ABCdef-_","content":"{}"},
        {"role":"tool","tool_call_id":"orphan id","content":"{}"}
    ])"));
    JsonPtr carried(context_for_model(messages.get()));
    CHECK(alen(carried.get())==7);
    const std::string text=json_object_to_json_string(carried.get());
    // Signed thinking stays with the model that wrote it; nothing else is lost.
    CHECK(text.find("secret plan")==std::string::npos&&text.find("_anthropic_content")==std::string::npos);
    CHECK(!strcmp(sget(at(carried.get(),0),"_turn"),"t1")&&!strcmp(sget(at(carried.get(),3),"content"),"again"));
    auto call_id=[&](size_t m,size_t k){return std::string(sget(at(get(at(carried.get(),m),"tool_calls"),k),"id"));};
    auto result_id=[&](size_t m){return std::string(sget(at(carried.get(),m),"tool_call_id"));};
    auto valid=[](const std::string &id){
        return !id.empty()&&id.size()<=40&&std::all_of(id.begin(),id.end(),[](char ch){return isalnum(static_cast<unsigned char>(ch))||ch=='_'||ch=='-';});
    };
    // Each result answers its own call, also when a provider reused the id.
    CHECK(call_id(1,0)==result_id(2)&&call_id(3,0)==result_id(4)&&call_id(3,1)==result_id(5));
    CHECK(call_id(1,0)!=call_id(3,0)&&call_id(3,1)=="toolu_01ABCdef-_");
    for(const auto &id:{call_id(1,0),call_id(3,0),call_id(3,1),result_id(6)})CHECK(valid(id));
    // The original is untouched.
    CHECK(get(at(messages.get(),1),"_anthropic_content")&&!strcmp(sget(at(messages.get(),2),"tool_call_id"),"functions.read_file:0"));
}
static void test_model_switch_requests(){
    App a=fresh();json_object_put(a.config);a.config=config("original","openai");
    put(a.config,"model",str("original-model"));put(a.config,"api_key",str("original-test-key"));
    const auto original=model_reply(nullptr,"ORIGINAL_FINISHED");const char *old_replies[]={original.c_str()};
    pid_t old_server=fake_server(&a,old_replies,1,200,1800);CHECK(!save_config(&a,a.config));
    App target;CHECK(!path_suffix(target.root,a.root,"/target-api"));CHECK(!mkdirs(target.root,0700));
    target.config=config("selected","anthropic");put(target.config,"model",str("selected-model"));put(target.config,"api_key",str("selected-test-key"));
    const char *new_replies[]={
        "{\"role\":\"assistant\",\"stop_reason\":\"end_turn\",\"content\":[{\"type\":\"text\",\"text\":\"QUEUED_ON_SELECTED\"}]}",
        "{\"role\":\"assistant\",\"stop_reason\":\"end_turn\",\"content\":[{\"type\":\"text\",\"text\":\"SECOND_QUEUED_ON_SELECTED\"}]}",
        "{\"role\":\"assistant\",\"stop_reason\":\"end_turn\",\"content\":[{\"type\":\"text\",\"text\":\"FOLLOW_ON_SELECTED\"}]}",
        "{\"role\":\"assistant\",\"stop_reason\":\"end_turn\",\"content\":[{\"type\":\"text\",\"text\":\"RESTART_ON_SELECTED\"}]}"
    };
    pid_t new_server=fake_server(&target,new_replies,4);CHECK(!save_config(&a,target.config));CHECK(!activate(&a,"original"));
    int master=-1;struct winsize window{40,110,0,0};pid_t child=forkpty(&master,nullptr,nullptr,&window);CHECK(child>=0);
    if(!child){setenv("TERM","xterm-256color",1);setenv("NO_COLOR","1",1);execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
    std::string output;type_terminal(master,output,"1\n1\noriginal work\n");CHECK(terminal_until(master,output,"Thinking..."));
    output.clear();type_terminal(master,output,"pending work\npending follow\n/\n1\n2\n");
    CHECK(terminal_until(master,output,"now uses selected-model"));
    CHECK(terminal_until(master,output,"SECOND_QUEUED_ON_SELECTED"));wait_for_chat_prompt(master,output,"SECOND_QUEUED_ON_SELECTED");
    CHECK(output.find("ORIGINAL_FINISHED")!=std::string::npos);
    // Re-entering and reselecting the current model must retain its context.
    output.clear();CHECK(write(master,"\x04",1)==1);CHECK(terminal_until(master,output,"Choose a conversation"));
    output.clear();type_terminal(master,output,"1\n/\n1\n2\nfollow work\n");
    CHECK(terminal_until(master,output,"FOLLOW_ON_SELECTED"));wait_for_chat_prompt(master,output,"FOLLOW_ON_SELECTED");
    leave_chat_and_exit(master);CHECK(reap_pty(master,child)==0);
    child=forkpty(&master,nullptr,nullptr,&window);CHECK(child>=0);
    if(!child){setenv("TERM","xterm-256color",1);setenv("NO_COLOR","1",1);execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
    output.clear();CHECK(terminal_until(master,output,"selected-model · "));
    CHECK(output.find("selected-model · ")!=std::string::npos&&output.find(" Token · Current")==std::string::npos);
    type_terminal(master,output,"1\n1\nrestart work\n");CHECK(terminal_until(master,output,"RESTART_ON_SELECTED"));wait_for_chat_prompt(master,output,"RESTART_ON_SELECTED");
    leave_chat_and_exit(master);CHECK(reap_pty(master,child)==0);
    server_done(old_server);server_done(new_server);
    App defaults{};CHECK(!store_load(&defaults));
    CHECK(!strcmp(sget(defaults.config,"profile"),"original"));
    app_cleanup(&defaults);
    JsonPtr old_request(capture(&a,0));CHECK(!strcmp(sget(old_request.get(),"path"),"/v1/chat/completions"));CHECK(strstr(sget(old_request.get(),"authorization"),"original-test-key"));
    const char *expected[]={"pending work","pending follow","follow work","restart work"};
    for(int i=0;i<4;i++){
        JsonPtr request(capture(&target,i));J *body=get(request.get(),"body"),*messages=get(body,"messages");
        CHECK(!strcmp(sget(request.get(),"path"),"/v1/messages"));CHECK(!get(request.get(),"authorization"));CHECK(strstr(sget(request.get(),"key"),"selected-test-key"));
        // The new model continues the conversation: it sees the first request and its answer.
        CHECK(!strcmp(sget(body,"model"),"selected-model"));CHECK(!get(body,"system"));CHECK(alen(messages)==static_cast<size_t>(i*2+3));
        CHECK(!strcmp(sget(at(get(at(messages,alen(messages)-1),"content"),0),"text"),expected[i]));
        const std::string sent=json_object_to_json_string(messages);
        CHECK(sent.find("original work")!=std::string::npos&&sent.find("ORIGINAL_FINISHED")!=std::string::npos);
    }
    app_cleanup(&target);app_cleanup(&a);
}
static int mcp_fixture(){
    char *line=nullptr;size_t capacity=0;
    while(getline(&line,&capacity,stdin)>0){
        JsonPtr message(json_tokener_parse(line));const char *method=sget(message.get(),"method");
        if(!*method||!get(message.get(),"id"))continue;
        JsonPtr response(obj());put(response.get(),"jsonrpc",str("2.0"));put(response.get(),"id",copy(get(message.get(),"id")));
        J *result=obj();
        if(!strcmp(method,"initialize")){
            puts("{\"jsonrpc\":\"2.0\",\"id\":\"server-ping\",\"method\":\"ping\"}");
            put(result,"protocolVersion",str("2025-06-18"));J *capabilities=obj();put(capabilities,"tools",obj());put(result,"capabilities",capabilities);
        }else if(!strcmp(method,"tools/list")){
            bool second=*sget(get(message.get(),"params"),"cursor");
            J *tools=arr(),*tool=obj();put(tool,"name",str(second?"fail":"echo"));
            put(tool,"description",str("MCP fixture"));
            J *schema=json_tokener_parse("{\"type\":\"object\",\"properties\":{\"value\":{\"type\":\"object\"}},\"required\":[\"value\"]}");
            put(tool,"inputSchema",schema);add(tools,tool);put(result,"tools",tools);
            if(!second)put(result,"nextCursor",str("next"));
        }else if(!strcmp(method,"tools/call")){
            J *params=get(message.get(),"params");
            put(result,"isError",json_object_new_boolean(!strcmp(sget(params,"name"),"fail")));
            put(result,"structuredContent",copy(get(params,"arguments")));
            put(result,"pid",json_object_new_int(getpid()));
            put(result,"inheritedSecret",json_object_new_boolean(getenv("MCP_TEST_SECRET")!=nullptr));
            put(result,"explicitEnv",str(getenv("EXPLICIT_VALUE")));
            put(result,"xauthority",str(getenv("XAUTHORITY")));
            J *content=arr(),*item=obj();put(item,"type",str("text"));put(item,"text",str("MCP_ECHO_OK"));add(content,item);put(result,"content",content);
        }else{put(result,"unexpected",str(method));}
        put(response.get(),"result",result);puts(json_object_to_json_string_ext(response.get(),JSON_C_TO_STRING_PLAIN));fflush(stdout);
    }
    free(line);return 0;
}
static std::string self_executable(){
#ifdef __APPLE__
    char buf[PATH_MAX];
    uint32_t sz=sizeof buf;
    CHECK(_NSGetExecutablePath(buf,&sz)==0);
    char resolved[PATH_MAX];
    return realpath(buf,resolved)?std::string(resolved):std::string(buf);
#else
    return path_text(fs::read_symlink("/proc/self/exe"));
#endif
}
static void test_mcp(){
    App a=fresh();JsonPtr servers(obj()),entry(obj());
    put(entry.get(),"command",str(self_executable().c_str()));
    J *arguments=arr();add(arguments,str("--mcp-fixture"));put(entry.get(),"args",arguments);
    J *environment=obj();put(environment,"EXPLICIT_VALUE",str("explicit-test-value"));put(entry.get(),"env",environment);
    put(servers.get(),"fixture",entry.release());CHECK(mcp_save(a,servers.get()));
    char path[PATH_MAX];CHECK(!path_suffix(path,a.config_dir,"/mcp.json"));struct stat mode{};CHECK(!stat(path,&mode));CHECK((mode.st_mode&0777)==0600);
    JsonPtr invalid(copy(servers.get()));put(get(invalid.get(),"fixture"),"disabled",str("false"));CHECK(!mcp_save(a,invalid.get()));
    JsonPtr loaded(mcp_load(a));CHECK(json_object_equal(loaded.get(),servers.get()));
    CHECK(!path_suffix(path,a.root,"/import.json"));const char *duplicate="{\"mcpServers\":{\"fixture\":{\"command\":\"bad\"}}}";CHECK(!atomic_file(path,duplicate,strlen(duplicate),0600));CHECK(!mcp_import(a,path));
    JsonPtr before_import(mcp_load(a));
    CHECK(!mcp_import_json(a,"{broken"));
    CHECK(strstr(a.error,"JSON"));
    CHECK(!mcp_import_json(a,"{}"));
    CHECK(!mcp_import_json(a,"{\"mcpServers\":{}}"));
    CHECK(!mcp_import_json(a,std::string(256001,'x')));
    JsonPtr after_failed_import(mcp_load(a));
    CHECK(json_object_equal(before_import.get(),after_failed_import.get()));
    CHECK(mcp_import_json(a,"{\"mcpServers\":{\"pasted\":{\"url\":\"https://example.invalid/mcp\",\"disabled\":true}}}"));
    CHECK(!mcp_import_json(a,"{\"mcpServers\":{\"pasted\":{\"url\":\"https://example.invalid/other\"}}}"));
    JsonPtr after_duplicate(mcp_load(a));
    CHECK(!strcmp(sget(get(after_duplicate.get(),"pasted"),"url"),"https://example.invalid/mcp"));
    const char *additional="{\"mcpServers\":{\"remote\":{\"url\":\"https://example.invalid/mcp\",\"disabled\":true}}}";
    CHECK(!atomic_file(path,additional,strlen(additional),0600));CHECK(mcp_import(a,path));
    loaded.reset(mcp_load(a));CHECK(json_object_object_length(loaded.get())==3);
    const char *inherited_xauthority=getenv("XAUTHORITY");
    std::string original_xauthority=inherited_xauthority?inherited_xauthority:"";
    const bool had_xauthority=inherited_xauthority!=nullptr;
    CHECK(!setenv("XAUTHORITY","/test/session.xauth",1));
    setenv("MCP_TEST_SECRET","must-not-leak",1);CHECK(mcp_prepare(a));unsetenv("MCP_TEST_SECRET");
    CHECK(!(had_xauthority?setenv("XAUTHORITY",original_xauthority.c_str(),1):unsetenv("XAUTHORITY")));
    JsonPtr tools(mcp_tools(a));CHECK(alen(tools.get())==2);std::string echo,fail;
    for(size_t i=0;i<alen(tools.get());i++){
        J *function=get(at(tools.get(),i),"function");
        if(strstr(sget(function,"description")," / echo."))echo=sget(function,"name");else fail=sget(function,"name");
    }
    CHECK(!echo.empty()&&!fail.empty());CHECK(echo.size()<=64);
    JsonPtr input(json_tokener_parse("{\"value\":{\"count\":3,\"ok\":true,\"list\":[1,2]}}"));
    {
        int saved_stdin=dup(STDIN_FILENO),null_in=open("/dev/null",O_RDONLY);
        CHECK(saved_stdin>=0&&null_in>=0&&dup2(null_in,STDIN_FILENO)>=0);
        close(null_in);
        a.yes=false;JsonPtr denied(mcp_call(a,echo.c_str(),input.get()));CHECK(bget(denied.get(),"denied"));
        CHECK(dup2(saved_stdin,STDIN_FILENO)>=0);
        close(saved_stdin);
    }
    a.yes=true;JsonPtr result(mcp_call(a,echo.c_str(),input.get()));CHECK(!tool_failed(result.get()));
    CHECK(json_object_equal(get(result.get(),"structuredContent"),input.get()));CHECK(!bget(result.get(),"inheritedSecret"));
    CHECK(!strcmp(sget(result.get(),"xauthority"),"/test/session.xauth"));
    CHECK(!strcmp(sget(result.get(),"explicitEnv"),"explicit-test-value"));pid_t child=iget(result.get(),"pid",0);CHECK(child>0);
    // If a stdio MCP server crashes between turns, mcp_prepare restarts it automatically.
    CHECK(kill(child,SIGKILL)==0);
    {double until=monotime()+2;while(alive(child)&&monotime()<until)usleep(10000);}
    CHECK(mcp_prepare(a));
    result.reset(mcp_call(a,echo.c_str(),input.get()));CHECK(!tool_failed(result.get()));
    pid_t restarted=iget(result.get(),"pid",0);CHECK(restarted>0&&restarted!=child);
    child=restarted;
    JsonPtr failed(mcp_call(a,fail.c_str(),input.get()));CHECK(tool_failed(failed.get()));
    CHECK(!workflow(&a,{model_tool("external",echo.c_str(),copy(input.get())),model_reply(nullptr,"MCP model integration complete")}));
    JsonPtr request(capture(&a,0));J *defs=get(get(request.get(),"body"),"tools");CHECK(alen(defs)==18);
    JsonPtr follow(capture(&a,1));J *messages=get(get(follow.get(),"body"),"messages");CHECK(strstr(sget(at(messages,alen(messages)-1),"content"),"MCP_ECHO_OK"));
    mcp_close(a);CHECK(kill(child,0)<0&&errno==ESRCH);
    put(get(loaded.get(),"fixture"),"disabled",json_object_new_boolean(true));CHECK(mcp_save(a,loaded.get()));CHECK(mcp_prepare(a));tools.reset(mcp_tools(a));CHECK(alen(tools.get())==0);
    app_cleanup(&a);
}
// ---------------------------------------------------------------------------
// Platform features: layout, Markdown, diff preview, headless mode, presets.
// ---------------------------------------------------------------------------
static void test_layout_and_markdown(){
    CHECK(ui_width("\033[38;5;111m中文ab\033[0m")==6);
    const std::string clipped=ui_clip("\033[1mabcdefghij\033[0m",5);
    CHECK(ui_width(clipped)==5);
    CHECK(clipped.find("\033[0m")!=std::string::npos);
    const auto wrapped=ui_wrap("\033[38;5;114m+ abcdefghij\033[0m",6);
    CHECK(wrapped.size()==2);
    for(const auto &line:wrapped)CHECK(ui_width(line)<=6);
    CHECK(wrapped[1].rfind("\033[38;5;114m",0)==0);
    // Narrow runs (paths, key names, English words) wrap whole; CJK text still
    // breaks between characters, and a run longer than a line breaks as before.
    CHECK(ui_word_width("~/Projects 下")==10);
    CHECK(ui_word_width("\033[38;5;214m~/Projects\033[0m 下")==10);
    CHECK(ui_word_width("中文")==0);
    CHECK(ui_word_width("Ctrl+D返回")==6);
    {
        const auto keys=ui_wrap("撤回 · Ctrl+D 返回",12);
        CHECK(keys.size()==2&&keys[1]=="Ctrl+D 返回");
        const auto path=ui_wrap("比如初始化 \033[38;5;214m~/Projects\033[0m 下的某个工程",16);
        size_t holding=0;
        for(const auto &line:path){
            CHECK(ui_width(line)<=16);
            holding+=line.find("~/Projects")!=std::string::npos;
        }
        CHECK(holding==1);
        CHECK(ui_wrap("中文中文中文",5).size()==3);
        const auto long_word=ui_wrap("abcdefghijklmnop",5);
        CHECK(long_word.size()==4&&long_word[3]=="p");

        // The transcript keeps the hanging indent on the row a word moves to,
        // and a space never opens a wrapped row.
        std::vector<std::string> rows;
        layout_transcript_rows("  比如初始化 ~/Projects 下的某个工程\n",16,rows);
        CHECK(rows.size()==3&&rows[1].rfind("  ~/Projects",0)==0);
        for(const auto &row:rows)CHECK(ui_width(row)<=16);
        rows.clear();
        layout_transcript_rows("abcd efgh ijkl\n",9,rows);
        CHECK(rows.size()==2&&rows[0]=="abcd efgh"&&rows[1]=="ijkl");
        rows.clear();
        layout_transcript_rows("中文中文中文\n",5,rows);
        CHECK(rows.size()==3);
        rows.clear();
        layout_transcript_rows("/ 命令面板 · Shift+Tab 计划模式 · @+Tab 选文件 · /rewind 回退 · /undo 撤回 · Ctrl+D 返回\n",40,rows);
        for(const auto &row:rows){
            CHECK(row.find("Ctr")==std::string::npos||row.find("Ctrl+D")!=std::string::npos);
            CHECK(row.find("Shi")==std::string::npos||row.find("Shift+Tab")!=std::string::npos);
        }
    }
    // Without colour the reply is untouched apart from the hanging indent, and
    // terminal control bytes from the model never reach the terminal.
    {
        MarkdownStream plain(false,2);
        std::string out=plain.feed("# Title\nline **two**\x1b[31m");
        out+=plain.finish();
        CHECK(out=="# Title\n  line **two**[31m");
    }
    // With colour the structure is styled identically however it is chunked.
    const std::string source="# 标题\n- 第一项 **重点**\n普通 `code` 文本\n```cpp\nint x=1;\n```\n> 引用\n---\n";
    std::string whole,chunked;
    {MarkdownStream md(true,0);whole=md.feed(source);whole+=md.finish();}
    {MarkdownStream md(true,0);for(char c:source)chunked+=md.feed(std::string(1,c));chunked+=md.finish();}
    CHECK(whole==chunked);
    CHECK(whole.find("# ")==std::string::npos);
    CHECK(whole.find("标题")!=std::string::npos);
    CHECK(whole.find("•")!=std::string::npos);
    CHECK(whole.find("**")==std::string::npos);
    CHECK(whole.find("\033[1m")!=std::string::npos);
    CHECK(whole.find('`')==std::string::npos);
    CHECK(whole.find("┌─")!=std::string::npos&&whole.find("└─")!=std::string::npos);
    CHECK(whole.find("│ ")!=std::string::npos&&whole.find("int x=1;")!=std::string::npos);
    CHECK(whole.find("▎")!=std::string::npos);
    CHECK(whole.find("────")!=std::string::npos);
    // Inside `code` stars are literal; bold must not swallow them.
    {
        MarkdownStream md(true,0);
        std::string out=md.feed("use `**kwargs` and `2**10` here\n");out+=md.finish();
        CHECK(out.find("**kwargs")!=std::string::npos&&out.find("2**10")!=std::string::npos);
        CHECK(out.find("\033[1m")==std::string::npos);
    }
    // A ```python line inside a ````markdown block is content, not a close.
    {
        MarkdownStream md(true,0);
        std::string raw=md.feed("````markdown\n```python\n# not a heading\n```\n````\nafter\n");raw+=md.finish();
        std::string out;
        for(size_t i=0;i<raw.size();i++){
            if(raw[i]=='\033'){while(i<raw.size()&&raw[i]!='m')i++;continue;}
            out+=raw[i];
        }
        CHECK(out.find("┌─ markdown")!=std::string::npos);
        CHECK(out.find("│ ```python")!=std::string::npos);
        CHECK(out.find("│ # not a heading")!=std::string::npos);
        CHECK(out.find("│ ```\n")!=std::string::npos);
        CHECK(out.find("└─\nafter")!=std::string::npos);
    }
    // Emoji drawn two cells wide count as two; interface glyphs stay one.
    CHECK(ui_width("✅")==2&&ui_width("❌")==2&&ui_width("🚀")==2&&ui_width("⭐")==2);
    CHECK(ui_width("⏺")==1&&ui_width("⎿")==1&&ui_width("❯")==1&&ui_width("✓")==1);
    // Plain lines stay byte-identical, so ordinary replies look as before.
    {MarkdownStream md(true,2);std::string out=md.feed("PLAIN_REPLY\nnext");out+=md.finish();CHECK(out=="PLAIN_REPLY\n  next");}
}
static std::string capture_stdout(const std::function<void()> &body){
    fflush(stdout);
    FILE *log=tmpfile();CHECK(log);
    int saved=dup(STDOUT_FILENO);CHECK(saved>=0);
    CHECK(dup2(fileno(log),STDOUT_FILENO)>=0);
    body();
    fflush(stdout);
    CHECK(dup2(saved,STDOUT_FILENO)>=0);close(saved);
    long size=ftell(log);CHECK(size>=0);rewind(log);
    std::string text(static_cast<size_t>(size),'\0');
    CHECK(fread(text.data(),1,text.size(),log)==text.size());
    fclose(log);
    return text;
}
static void test_diff_preview(){
    CHECK(set_language("zh"));
    App a=fresh();a.yes=true;a.verbose=true;
    const char *original="alpha\nbeta\ngamma\ndelta\n";
    fixture(&a,"/diff.txt",original,strlen(original));
    char *hash=sha256(original,strlen(original));
    JsonPtr edit(args("diff.txt"));
    put(edit.get(),"old_text",str("beta"));
    put(edit.get(),"new_text",str("BETA"));
    put(edit.get(),"expected_sha256",str(hash));
    free(hash);
    JsonPtr result;
    std::string shown=capture_stdout([&]{result.reset(tool_call(&a,"edit_file",edit.get()));});
    CHECK(bget(result.get(),"verified"));
    CHECK(iget(result.get(),"line",0)==2);
    CHECK(shown.find("修改 diff.txt（+1 −1 行）")!=std::string::npos);
    CHECK(shown.find("@@ 第 2 行 @@")!=std::string::npos);
    CHECK(shown.find("- beta")!=std::string::npos&&shown.find("+ BETA")!=std::string::npos);
    // A whole-file overwrite shows only the changed middle with context.
    JsonPtr read(tool_call(&a,"read_file",JsonPtr(args("diff.txt")).get()));
    JsonPtr write(args("diff.txt"));
    put(write.get(),"content",str("alpha\nBETA\nGAMMA\ndelta\n"));
    put(write.get(),"expected_sha256",str(sget(read.get(),"sha256")));
    shown=capture_stdout([&]{result.reset(tool_call(&a,"write_file",write.get()));});
    CHECK(bget(result.get(),"verified"));
    CHECK(shown.find("覆盖 diff.txt（+1 −1 行）")!=std::string::npos);
    CHECK(shown.find("  alpha")!=std::string::npos&&shown.find("- gamma")!=std::string::npos);
    CHECK(shown.find("+ GAMMA")!=std::string::npos&&shown.find("  delta")!=std::string::npos);
    JsonPtr created(args("new.txt"));
    put(created.get(),"content",str("one\ntwo\n"));
    put(created.get(),"expected_sha256",nullptr);
    shown=capture_stdout([&]{result.reset(tool_call(&a,"write_file",created.get()));});
    CHECK(shown.find("新建 new.txt（+2 −0 行）")!=std::string::npos);
    app_cleanup(&a);
}
struct Captured {int status=-1;std::string out,err;};
static Captured run_desk(const std::vector<std::string> &arguments,const std::vector<std::pair<std::string,std::string>> &environment,const std::string &input){
    int in[2],out[2],errs[2];
    CHECK(!pipe(in)&&!pipe(out)&&!pipe(errs));
    pid_t child=fork();CHECK(child>=0);
    if(!child){
        dup2(in[0],0);dup2(out[1],1);dup2(errs[1],2);
        for(int fd:{in[0],in[1],out[0],out[1],errs[0],errs[1]})close(fd);
        for(const auto &[key,value]:environment)setenv(key.c_str(),value.c_str(),1);
        std::vector<char *> argv{const_cast<char *>("desk")};
        for(const auto &argument:arguments)argv.push_back(const_cast<char *>(argument.c_str()));
        argv.push_back(nullptr);
        execv("./build/desk",argv.data());
        _exit(127);
    }
    close(in[0]);close(out[1]);close(errs[1]);
    if(!input.empty())CHECK(write(in[1],input.data(),input.size())==static_cast<ssize_t>(input.size()));
    close(in[1]);
    Captured result;
    bool out_open=true,err_open=true;
    double until=monotime()+20;
    while((out_open||err_open)&&monotime()<until){
        pollfd fds[2]={{out[0],POLLIN,0},{errs[0],POLLIN,0}};
        if(poll(fds,2,100)<=0)continue;
        char buffer[4096];
        if(out_open&&(fds[0].revents&(POLLIN|POLLHUP))){ssize_t n=read(out[0],buffer,sizeof buffer);if(n>0)result.out.append(buffer,static_cast<size_t>(n));else out_open=false;}
        if(err_open&&(fds[1].revents&(POLLIN|POLLHUP))){ssize_t n=read(errs[0],buffer,sizeof buffer);if(n>0)result.err.append(buffer,static_cast<size_t>(n));else err_open=false;}
    }
    close(out[0]);close(errs[0]);
    int status=0;
    pid_t ended=0;
    double wuntil=monotime()+10;
    while(monotime()<wuntil&&(ended=waitpid(child,&status,WNOHANG))==0)usleep(5000);
    if(ended!=child){kill(child,SIGKILL);waitpid(child,&status,0);}
    CHECK(ended==child);
    result.status=WIFEXITED(status)?WEXITSTATUS(status):-1;
    return result;
}
static std::vector<std::pair<std::string,std::string>> model_environment(App &a){
    return {{"DESK_BASE_URL",sget(a.config,"base_url")},{"DESK_MODEL","model-test"},{"DESK_API_KEY","fake-test-key"},{"DESK_API_TYPE","openai"},{"NO_COLOR","1"}};
}
static void test_headless(){
    // --json: stdout carries exactly one result object; progress goes to stderr.
    {
        App a=fresh();json_object_put(a.config);a.config=config("headless-json","openai");
        fixture(&a,"/note.txt","note body",9);
        const auto first=model_tool("read","read_file",args("note.txt")),second=model_reply(nullptr,"JSON_DONE");
        const char *responses[]={first.c_str(),second.c_str()};
        pid_t server=fake_server(&a,responses,2);
        auto run=run_desk({"--json","--lang","en","--workspace",a.root,"-p","read the note"},model_environment(a),"");
        server_done(server);
        CHECK(run.status==0);
        CHECK(std::count(run.out.begin(),run.out.end(),'\n')==1);
        JsonPtr result(json_tokener_parse(run.out.c_str()));
        CHECK(result);
        CHECK(!strcmp(sget(result.get(),"status"),"completed"));
        CHECK(!strcmp(sget(result.get(),"reply"),"JSON_DONE"));
        CHECK(!strcmp(sget(result.get(),"model"),"model-test"));
        CHECK(alen(get(result.get(),"tools"))==1);
        J *tool=at(get(result.get(),"tools"),0);
        CHECK(!strcmp(sget(tool,"name"),"read_file")&&!strcmp(sget(tool,"target"),"note.txt")&&bget(tool,"ok"));
        CHECK(run.out.find("fake-test-key")==std::string::npos&&run.err.find("fake-test-key")==std::string::npos);
        app_cleanup(&a);
    }
    // Piped stdout and "-p -": only the raw final reply is printed on stdout.
    {
        App a=fresh();json_object_put(a.config);a.config=config("headless-text","openai");
        const auto reply=model_reply(nullptr,"# Heading\nTEXT_DONE");
        const char *responses[]={reply.c_str()};
        pid_t server=fake_server(&a,responses,1);
        auto run=run_desk({"--lang","en","--workspace",a.root,"-p","-"},model_environment(a),"summarize from stdin\n");
        server_done(server);
        CHECK(run.status==0);
        CHECK(run.out=="# Heading\nTEXT_DONE\n");
        JsonPtr request(capture(&a,0));J *messages=get(get(request.get(),"body"),"messages");
        CHECK(!strcmp(sget(at(messages,alen(messages)-1),"content"),"summarize from stdin"));
        app_cleanup(&a);
    }
    // Without a terminal an approval cannot be answered: the result says so.
    for(bool allowed:{false,true}){
        App a=fresh();json_object_put(a.config);a.config=config("headless-approval","openai");
        J *write=args("made.txt");put(write,"content",str("made"));put(write,"expected_sha256",nullptr);
        const auto action=model_tool("write","write_file",write),done=model_reply(nullptr,"WROTE");
        const char *responses[]={action.c_str(),done.c_str()};
        pid_t server=fake_server(&a,responses,allowed?2:1);
        std::vector<std::string> arguments{"--json","--lang","en","--workspace",a.root};
        if(allowed){arguments.push_back("--approval");arguments.push_back("edit");}
        arguments.push_back("-p");arguments.push_back("create made.txt");
        auto run=run_desk(arguments,model_environment(a),"");
        server_done(server);
        JsonPtr result(json_tokener_parse(run.out.c_str()));
        CHECK(result);
        const std::string path=std::string(a.root)+"/made.txt";
        if(allowed){
            CHECK(run.status==0&&!strcmp(sget(result.get(),"status"),"completed"));
            CHECK(access(path.c_str(),F_OK)==0);
        }else{
            CHECK(run.status==1&&!strcmp(sget(result.get(),"status"),"approval_required"));
            CHECK(strstr(sget(result.get(),"error"),"--approval"));
            CHECK(access(path.c_str(),F_OK)!=0);
            // Nobody refused: the tool result says approval could not be asked,
            // and numbers print short (no 2.8999999999999999).
            J *calls=get(result.get(),"tools");
            CHECK(alen(calls)==1&&strstr(sget(at(calls,0),"error"),"no interactive terminal"));
            CHECK(!strstr(sget(at(calls,0),"error"),"declined"));
            const std::string raw=run.out;
            const size_t at_elapsed=raw.find("\"elapsed_seconds\":");
            CHECK(at_elapsed!=std::string::npos);
            const std::string number=raw.substr(at_elapsed+18,raw.find_first_of(",}",at_elapsed)-at_elapsed-18);
            CHECK(!number.empty()&&number.size()<=6);
        }
        app_cleanup(&a);
    }
    // Bad approval values are a usage error, and doctor reports in JSON.
    {
        App a=fresh();
        auto bad=run_desk({"--approval","maybe","-p","x"},{},"");
        CHECK(bad.status==2);
        auto doctor=run_desk({"doctor","--json","--workspace",a.root},{},"");
        JsonPtr report(json_tokener_parse(doctor.out.c_str()));
        CHECK(report);
        CHECK(!bget(report.get(),"model_configured")&&bget(report.get(),"workspace_writable"));
        CHECK(!strcmp(sget(report.get(),"version"),VERSION));
        app_cleanup(&a);
    }
}
static void test_provider_presets(){
    App a=fresh();
    const auto reply=model_reply(nullptr,"The endpoint responds, but without a tool call.");
    const char *responses[]={"{\"data\":[{\"id\":\"alpha-model\"},{\"id\":\"beta-model\"}]}",reply.c_str()};
    J *probe=config("probe","openai");json_object_put(a.config);a.config=probe;
    pid_t server=fake_server(&a,responses,2);
    const std::string base=sget(a.config,"base_url");
    int master=-1;pid_t child=forkpty(&master,nullptr,nullptr,nullptr);CHECK(child>=0);
    if(!child){setenv("TERM","xterm-256color",1);setenv("NO_COLOR","1",1);execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
    std::string output;
    CHECK(terminal_until(master,output,"First run: choose Add model"));
    CHECK(terminal_until(master,output,"Select a number:"));
    output.clear();type_terminal(master,output,"3\n");
    CHECK(terminal_until(master,output,"[9] Ollama (local)"));
    CHECK(output.find("[3] DeepSeek")!=std::string::npos&&output.find("[1] OpenAI API")!=std::string::npos);
    CHECK(terminal_until(master,output,"Select a number:"));
    output.clear();type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"[model-1]"));
    output.clear();type_terminal(master,output,"\n");
    CHECK(terminal_until(master,output,"API URL ["));
    output.clear();type_terminal(master,output,base+"/chat/completions/\n");
    CHECK(terminal_until(master,output,"API Key"));
    output.clear();type_terminal(master,output,"\033[200~  fake-preset-key \n\033[201~\n");
    CHECK(terminal_until(master,output,"[2] beta-model"));
    CHECK(terminal_until(master,output,"Select a number:"));
    output.clear();type_terminal(master,output,"2\n");
    CHECK(terminal_until(master,output,"Save without testing"));
    CHECK(terminal_until(master,output,"Select a number:"));
    output.clear();type_terminal(master,output,"1\n");
    CHECK(terminal_until(master,output,"Connection test failed."));
    CHECK(terminal_until(master,output,"Save without testing"));
    CHECK(terminal_until(master,output,"Select a number:"));
    output.clear();type_terminal(master,output,"\n");
    CHECK(terminal_until(master,output,"Saved and selected this model."));
    CHECK(terminal_until(master,output,"1. beta-model"));
    CHECK(terminal_until(master,output,"Select a number:"));
    type_terminal(master,output,"0\n");
    CHECK(reap_pty(master,child,&output)==0);
    server_done(server);
    JsonPtr listing(capture(&a,0));
    CHECK(!strcmp(sget(listing.get(),"path"),"/v1/models"));
    App saved{};CHECK(!store_load(&saved));
    J *profile=get(get(saved.store,"profiles"),"model-1");
    CHECK(profile);
    CHECK(!strcmp(sget(profile,"model"),"beta-model"));
    CHECK(!strcmp(sget(profile,"api_key"),"fake-preset-key"));
    CHECK(output.find("fake-preset-key")==std::string::npos);
    app_cleanup(&saved);
    app_cleanup(&a);
}
static void test_code_outline_and_project_guide(){
    App a=fresh();
    json_object_put(a.config);a.config=config("outline-test","openai");

    auto write_rel=[&](const char *rel,const char *content){
        std::string s=std::string(a.root)+"/"+rel;
        auto slash=s.rfind('/');
        if(slash!=std::string::npos)CHECK(!mkdirs(s.substr(0,slash).c_str(),0700));
        CHECK(!atomic_file(s.c_str(),content,strlen(content),0600));
    };
    write_rel("src/engine.cpp",
        "// void commented_out() {}\n"
        "/*\nclass FakeBlockClass {\nvoid fake_method() {}\n};\n*/\n"
        "namespace core {\n"
        "struct Config {\n"
        "    int run_step(const char *literal = \"void not_a_fn() {}\") {\n"
        "        if (literal) { return 1; }\n"
        "        return 0;\n"
        "    }\n"
        "};\n"
        "int compute_total(int x,\n"
        "                  int y)\n"
        "{\n"
        "    return x + y;\n"
        "}\n"
        "}\n");
    write_rel("src/worker.py",
        "# def ignored_comment(): pass\n"
        "\"\"\"\n"
        "def ignored_docstring():\n"
        "    pass\n"
        "\"\"\"\n"
        "class TaskRunner:\n"
        "    async def execute(self, item):\n"
        "        return item\n"
        "\n"
        "def top_helper(flag=True):\n"
        "    return flag\n");
    write_rel("src/ui.ts",
        "export interface ViewProps { width: number; }\n"
        "export class PanelView {\n"
        "    render(): string { return `function fake() {}`; }\n"
        "}\n"
        "export const formatBadge = (n: number) => `${n}`;\n");

    JsonPtr one_args(args("src/engine.cpp"));
    JsonPtr one(tool_call(&a,"code_outline",one_args.get()));
    CHECK(!tool_failed(one.get()));
    std::string one_json=json_object_to_json_string_ext(one.get(),JSON_C_TO_STRING_PLAIN);
    CHECK(one_json.find("namespace core")!=std::string::npos);
    CHECK(one_json.find("struct Config")!=std::string::npos);
    CHECK(one_json.find("run_step")!=std::string::npos);
    CHECK(one_json.find("compute_total")!=std::string::npos);
    CHECK(one_json.find("commented_out")==std::string::npos);
    CHECK(one_json.find("FakeBlockClass")==std::string::npos);
    CHECK(one_json.find("not_a_fn")==std::string::npos);

    JsonPtr all_args(args("."));
    JsonPtr all(tool_call(&a,"code_outline",all_args.get()));
    CHECK(!tool_failed(all.get()));
    CHECK(iget(all.get(),"files_scanned",0)==3);
    std::string all_json=json_object_to_json_string_ext(all.get(),JSON_C_TO_STRING_PLAIN);
    CHECK(all_json.find("TaskRunner")!=std::string::npos);
    CHECK(all_json.find("top_helper")!=std::string::npos);
    CHECK(all_json.find("ignored_docstring")==std::string::npos);
    CHECK(all_json.find("ViewProps")!=std::string::npos);
    CHECK(all_json.find("formatBadge")!=std::string::npos);

    // Project guide: absent -> no system message; present -> injected on OpenAI and Anthropic.
    {
        J *u=obj();put(u,"role",str("user"));put(u,"content",str("hello"));add(a.messages,u);
        JsonPtr defs(schemas(&a));
        JsonPtr ctx_empty(context(&a,defs.get()));
        CHECK(alen(ctx_empty.get())==1);
        CHECK(!strcmp(sget(at(ctx_empty.get(),0),"role"),"user"));

        write_rel("AGENTS.md","Always run `make check-fast` before finishing.\n");
        JsonPtr ctx_guided(context(&a,defs.get()));
        CHECK(alen(ctx_guided.get())==2);
        CHECK(!strcmp(sget(at(ctx_guided.get(),0),"role"),"system"));
        CHECK(strstr(sget(at(ctx_guided.get(),0),"content"),"make check-fast")!=nullptr);

        JsonPtr anth_cfg(config("anth","anthropic"));
        JsonPtr native(native_payload(anth_cfg.get(),ctx_guided.get(),defs.get()));
        CHECK(strstr(sget(native.get(),"system"),"make check-fast")!=nullptr);
        CHECK(alen(get(native.get(),"messages"))==1);

        setenv("DESK_NO_PROJECT_GUIDE","1",1);
        JsonPtr ctx_off(context(&a,defs.get()));
        unsetenv("DESK_NO_PROJECT_GUIDE");
        CHECK(alen(ctx_off.get())==1);
        reset_session(&a);
    }

    // delegate_research runs an isolated read-only subagent without polluting parent messages.
    {
        const char *sub_replies[]={
            "data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"sub-1\",\"type\":\"function\",\"function\":{\"name\":\"code_outline\",\"arguments\":\"{\\\"path\\\":\\\"src/engine.cpp\\\"}\"}}]}}]}\n\n"
            "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}],\"usage\":{\"total_tokens\":19}}\n\n"
            "data: [DONE]\n\n",
            "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"compute_total is at src/engine.cpp:14.\"}}]}\n\n"
            "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}],\"usage\":{\"total_tokens\":23}}\n\n"
            "data: [DONE]\n\n"
        };
        pid_t srv=fake_server(&a,sub_replies,2);
        JsonPtr r_args(obj());
        put(r_args.get(),"question",str("Where is compute_total defined?"));
        put(r_args.get(),"path",str("src"));
        a.task_tokens=0;
        JsonPtr r_res(tool_call(&a,"delegate_research",r_args.get()));
        server_done(srv);
        CHECK(!tool_failed(r_res.get()));
        CHECK(strstr(sget(r_res.get(),"findings"),"src/engine.cpp:14")!=nullptr);
        CHECK(iget(r_res.get(),"steps",0)==2);
        CHECK(alen(get(r_res.get(),"inspected"))==1);
        CHECK(alen(a.messages)==0);
        CHECK(a.task_tokens==42);
    }
    app_cleanup(&a);
}

static void test_mentions_paste_and_multimodal(){
    App a=fresh();
    json_object_put(a.config);a.config=config("mention-test","openai");

    {
        size_t at_pos=99;std::string q;
        CHECK(!find_at_mention("contact dev@example.com",23,at_pos,q));
        CHECK(find_at_mention("check @src/ap",13,at_pos,q)&&at_pos==6&&q=="src/ap");
        CHECK(find_at_mention("@",1,at_pos,q)&&at_pos==0&&q.empty());
        CHECK(find_at_mention("open @\"my folder/fi",19,at_pos,q)&&at_pos==5&&q=="my folder/fi");
    }

    auto write_bin=[&](const char *rel,const void *data,size_t len){
        std::string s=std::string(a.root)+"/"+rel;
        auto slash=s.rfind('/');
        if(slash!=std::string::npos)CHECK(!mkdirs(s.substr(0,slash).c_str(),0700));
        CHECK(!atomic_file(s.c_str(),data,len,0600));
    };
    const char *notes="alpha_line_1\nbeta_line_2\ngamma_line_3\ndelta_line_4\n";
    write_bin("docs/uniq_notes.txt",notes,strlen(notes));
    write_bin(".env","SECRET=1\n",9);
    static const unsigned char tiny_png[]={
        0x89,'P','N','G',0x0d,0x0a,0x1a,0x0a,
        0x00,0x00,0x00,0x0d,'I','H','D','R',0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x01,
        0x08,0x02,0x00,0x00,0x00,0x90,0x77,0x53,0xde,0x00,0x00,0x00,0x00,'I','E','N','D',0xae,0x42,0x60,0x82
    };
    write_bin("assets/pixel.png",tiny_png,sizeof tiny_png);

    auto completed=workspace_complete_files(a,"uniq",8);
    CHECK(completed.size()==1&&completed[0]=="docs/uniq_notes.txt");
    auto env_try=workspace_complete_files(a,"env",8);
    CHECK(env_try.empty());

    {
        JsonPtr msg(prepare_user_message(&a,"Compare @docs/uniq_notes.txt:2-3 with @assets/pixel.png, ignore @.env."));
        CHECK(user_message_text(msg.get())=="Compare @docs/uniq_notes.txt:2-3 with @assets/pixel.png, ignore @.env.");
        J *blocks=get(msg.get(),"content");
        CHECK(json_object_is_type(blocks,json_type_array)&&alen(blocks)==2);
        const char *text_part=sget(at(blocks,0),"text");
        CHECK(strstr(text_part,"beta_line_2\ngamma_line_3")!=nullptr);
        CHECK(strstr(text_part,"alpha_line_1")==nullptr);
        CHECK(strstr(text_part,"SECRET")==nullptr);
        CHECK(!strcmp(sget(at(blocks,1),"type"),"image_url"));

        JsonPtr anth_cfg(config("anth-mm","anthropic"));
        JsonPtr msgs(arr());add(msgs.get(),copy(msg.get()));
        JsonPtr native(native_payload(anth_cfg.get(),msgs.get(),nullptr));
        J *nblocks=get(at(get(native.get(),"messages"),0),"content");
        CHECK(alen(nblocks)==2);
        CHECK(!strcmp(sget(at(nblocks,1),"type"),"image"));
        CHECK(!strcmp(sget(get(at(nblocks,1),"source"),"media_type"),"image/png"));
    }

    const char *pty_replies[]={
        "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"ALL_MULTIMODAL_OK\"}}]}\n\n"
        "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}],\"usage\":{\"total_tokens\":30}}\n\n"
        "data: [DONE]\n\n"
    };
    pid_t srv=fake_server(&a,pty_replies,1);
    CHECK(!save_config(&a,a.config));
    std::string clip_src=std::string(a.root)+"/assets/pixel.png";

    int master=-1;
    winsize window{24,90,0,0};
    pid_t child=forkpty(&master,nullptr,nullptr,&window);
    CHECK(child>=0);
    if(!child){
        setenv("TERM","xterm-256color",1);
        setenv("NO_COLOR","1",1);
        setenv("DESK_CLIPBOARD_IMAGE_FILE",clip_src.c_str(),1);
        unsetenv("DESK_NO_ARROW");
        unsetenv("DESK_NO_COMPOSER");
        execl("./build/desk","desk","--lang","en","--workspace",a.root,"chat",static_cast<char *>(nullptr));
        _exit(127);
    }
    std::string output;
    CHECK(terminal_until(master,output,"\033[?2004h"));
    output.clear();
    // Stage clipboard image via Ctrl+V hotkey.
    type_terminal(master,output,"\x16");
    CHECK(terminal_until(master,output,"Attached clipboard image"));
    output.clear();
    type_terminal(master,output,"@uniq\t");
    CHECK(terminal_until(master,output,"@docs/uniq_notes.txt "));
    output.clear();
    type_terminal(master,output,"\033[200~PASTE_ROW_A\nPASTE_ROW_B\033[201~");
    CHECK(terminal_until(master,output,"[Paste #1 · 2 lines]"));
    output.clear();
    type_terminal(master,output,"\r");
    CHECK(terminal_until(master,output,"ALL_MULTIMODAL_OK"));

    type_terminal(master,output,"\x04");
    CHECK(terminal_until(master,output,"0. Main menu"));
    type_terminal(master,output,"0\r");
    CHECK(terminal_until(master,output,"0. Exit"));
    type_terminal(master,output,"0\r");
    CHECK(reap_pty(master,child)==0);
    server_done(srv);

    JsonPtr cap(capture(&a,0));
    J *sent_msg=at(get(get(cap.get(),"body"),"messages"),0);
    CHECK(!get(sent_msg,"_display"));
    J *sent_blocks=get(sent_msg,"content");
    CHECK(json_object_is_type(sent_blocks,json_type_array)&&alen(sent_blocks)==2);
    const char *sent_text=sget(at(sent_blocks,0),"text");
    CHECK(strstr(sent_text,"PASTE_ROW_A\nPASTE_ROW_B")!=nullptr);
    CHECK(strstr(sent_text,"alpha_line_1")!=nullptr);
    CHECK(!strcmp(sget(at(sent_blocks,1),"type"),"image_url"));
    app_cleanup(&a);
}

static void test_v1_13_features(){
    App a=fresh();
    a.yes=true;
    a.desktop=true;

    // 1. Multi-edit turn undo (/undo) + newly created file removal + cache GC.
    std::string tracked_path=std::string(a.root)+"/tracked.txt";
    CHECK(!atomic_file(tracked_path.c_str(),"original-v1\n",12,0644));
    a.turn_id="0123456789abcdef0123456789abcdef";
    {
        JsonPtr r1(tool_call(&a,"read_file",JsonPtr(args("tracked.txt")).get()));
        JsonPtr e1(args("tracked.txt"));
        put(e1.get(),"old_text",str("original-v1"));
        put(e1.get(),"new_text",str("mid-v2"));
        put(e1.get(),"expected_sha256",str(sget(r1.get(),"sha256")));
        JsonPtr w1(tool_call(&a,"edit_file",e1.get()));
        CHECK(!get(w1.get(),"error"));

        JsonPtr e2(args("tracked.txt"));
        put(e2.get(),"old_text",str("mid-v2"));
        put(e2.get(),"new_text",str("final-v3"));
        put(e2.get(),"expected_sha256",str(sget(w1.get(),"sha256")));
        JsonPtr w2(tool_call(&a,"edit_file",e2.get()));
        CHECK(!get(w2.get(),"error"));

        JsonPtr cr(args("brand_new.txt"));
        put(cr.get(),"content",str("created in turn\n"));
        put(cr.get(),"expected_sha256",nullptr);
        JsonPtr wc(tool_call(&a,"write_file",cr.get()));
        CHECK(!get(wc.get(),"error"));
    }
    std::string bdir=std::string(a.root)+"/.desk-agent/backups";
    CHECK(!mkdirs(bdir.c_str(),0700));
    for(int i=0;i<38;i++){
        char orphan[PATH_MAX];
        snprintf(orphan,sizeof orphan,"%s/orphan-%02d.bak",bdir.c_str(),i);
        CHECK(!atomic_file(orphan,"x",1,0600));
    }
    prune_workspace_cache(a);
    std::string undo_msg;
    // A directory in the restore target blocks one entry. Undo must remove
    // the new file now and retain the blocked entry for a later retry.
    CHECK(!unlink(tracked_path.c_str()));
    CHECK(!mkdir(tracked_path.c_str(),0700));
    CHECK(!undo_last_turn(a,undo_msg));
    CHECK(undo_msg.find("tracked.txt")!=std::string::npos);
    std::string created_path=std::string(a.root)+"/brand_new.txt";
    CHECK(!fs::exists(fs_path(created_path)));
    CHECK(!rmdir(tracked_path.c_str()));
    CHECK(!atomic_file(created_path.c_str(),"keep",4,0600));
    CHECK(undo_last_turn(a,undo_msg));
    char *restored=read_bytes(tracked_path.c_str(),1024,nullptr);
    CHECK(restored&&!strcmp(restored,"original-v1\n"));
    free(restored);
    CHECK(fs::exists(fs_path(created_path)));
    CHECK(!undo_last_turn(a,undo_msg));

    // 2. Regex search, file_pattern glob, and .gitignore filtering.
    CHECK(!atomic_file((std::string(a.root)+"/.gitignore").c_str(),"ignored_out/\n*.gen.cpp\n",23,0600));
    CHECK(!mkdirs((std::string(a.root)+"/ignored_out").c_str(),0700));
    CHECK(!mkdirs((std::string(a.root)+"/pkg").c_str(),0700));
    CHECK(!atomic_file((std::string(a.root)+"/ignored_out/skip.cpp").c_str(),"int target_fn_42() { return 0; }\n",33,0600));
    CHECK(!atomic_file((std::string(a.root)+"/pkg/auto.gen.cpp").c_str(),"int target_fn_99() { return 0; }\n",33,0600));
    CHECK(!atomic_file((std::string(a.root)+"/pkg/keep.cpp").c_str(),"int target_fn_77() { return 77; }\n",34,0600));
    CHECK(!atomic_file((std::string(a.root)+"/pkg/readme.md").c_str(),"target_fn_88 in markdown\n",25,0600));
    {
        JsonPtr sq(args("."));
        put(sq.get(),"query",str("target_fn_[0-9]+\\("));
        put(sq.get(),"regex",json_object_new_boolean(true));
        put(sq.get(),"file_pattern",str("*.{cpp,hpp}"));
        JsonPtr sr(tool_call(&a,"search_text",sq.get()));
        CHECK(!get(sr.get(),"error"));
        J *matches=get(sr.get(),"matches");
        CHECK(alen(matches)==1);
        CHECK(!strcmp(sget(at(matches,0),"path"),"pkg/keep.cpp"));

        JsonPtr bad_re(args("."));
        put(bad_re.get(),"query",str("[unclosed"));
        put(bad_re.get(),"regex",json_object_new_boolean(true));
        JsonPtr bad_res(tool_call(&a,"search_text",bad_re.get()));
        CHECK(get(bad_res.get(),"error"));

        // Regex searches skip files and lines that lack the text every match
        // must contain; the extraction stays empty whenever it cannot be sure.
        CHECK(required_literal("str[a-z]+_chk\\(")=="_chk(");
        CHECK(required_literal("foo|barbaz").empty());
        CHECK(required_literal("colou?r")=="colo");
        CHECK(required_literal("ab+cdef")=="cdef");
        CHECK(required_literal("a.*bcd")=="bcd");
        CHECK(required_literal("(foo)?barbaz")=="barbaz");
        CHECK(required_literal("\\bword\\b")=="word");
        CHECK(required_literal("\\d+px_size")=="px_size");
        CHECK(required_literal("[abc]+def")=="def");
        CHECK(required_literal("abc+?d")=="abc");
        CHECK(required_literal("a\\.b\\(c")=="a.b(c");
        CHECK(required_literal("[(]abc[)]")=="abc");
        CHECK(required_literal("(a[)]b)cde")=="cde");
        CHECK(required_literal("x{2,3}y").empty());
        CHECK(required_literal("(unclosed").empty());
        // An escape takes its operand along: \x41 is "A", never the text "41".
        CHECK(required_literal("\\x41BCD")=="BCD");
        CHECK(required_literal(std::string("\\")+"u0041bcd")=="bcd");
        CHECK(required_literal("foo\\cIbarx")=="barx");
        CHECK(required_literal("(a)\\12xyz")=="xyz");
        const char *escaped="ABCD = 1;\n";
        CHECK(!atomic_file((std::string(a.root)+"/pkg/escaped.txt").c_str(),escaped,strlen(escaped),0600));
        {
            JsonPtr rq(args("pkg"));
            put(rq.get(),"query",str("\\x41BCD ="));
            put(rq.get(),"regex",json_object_new_boolean(true));
            put(rq.get(),"file_pattern",str("escaped.txt"));
            JsonPtr rr(tool_call(&a,"search_text",rq.get()));
            CHECK(!get(rr.get(),"error")&&alen(get(rr.get(),"matches"))==1);
        }
        const char *spelling="colour = 1;\ncolor = 2;\ncolr = 3;\nCOLOUR = 4;\n";
        CHECK(!atomic_file((std::string(a.root)+"/pkg/spelling.txt").c_str(),spelling,strlen(spelling),0600));
        for(const auto &[pattern,ci,expected]:std::vector<std::tuple<const char *,bool,size_t>>{
                {"colou?r =",false,2},{"colou?r =",true,3},{"col[o]?u?r =",false,3},{"^colr",false,1},{"COLOU?R",false,1}}){
            JsonPtr rq(args("pkg"));
            put(rq.get(),"query",str(pattern));
            put(rq.get(),"regex",json_object_new_boolean(true));
            if(ci)put(rq.get(),"case_insensitive",json_object_new_boolean(true));
            put(rq.get(),"file_pattern",str("*.txt"));
            JsonPtr rr(tool_call(&a,"search_text",rq.get()));
            CHECK(!get(rr.get(),"error")&&alen(get(rr.get(),"matches"))==expected);
        }

        auto completed=workspace_complete_files(a,"target",20);
        for(const auto &c:completed)CHECK(c.find("ignored_out")==std::string::npos&&c.find(".gen.cpp")==std::string::npos);
        auto keep_comp=workspace_complete_files(a,"keep",10);
        CHECK(!keep_comp.empty()&&keep_comp[0]=="pkg/keep.cpp");
    }

    // 3. Smarter shell approval granularity & session command rules.
    CHECK(safe_readonly_command("git status --short"));
    CHECK(safe_readonly_command("ls -la pkg"));
    CHECK(!safe_readonly_command("rg --pre=sh target ."));
    CHECK(!safe_readonly_command("git status && rm -rf /"));
    CHECK(!safe_readonly_command("cat pkg/keep.cpp | sh"));
    CHECK(!safe_readonly_command("git checkout -f"));
    // Options that write files or run programs need approval.
    for(const char *risky:{"git diff --output=/tmp/x","git log --out=notes.txt","git show --ext-diff HEAD",
                           "git diff --textconv","rg --hostname-bin=sh x .","rg --pre sh x","date -s 2020-01-01",
                           "date -us 2020-01-01","date --set=2020-01-01","file -C -m magic","file -bC x",
                           "date --s 2020-01-01","date --se=2020-01-01","git diff --o=out.txt","file --c -m magic"})
        CHECK(!safe_readonly_command(risky));
    for(const char *fine:{"git diff --stat","git log --oneline -5","git show HEAD:README.md","rg -n --pre-glob '*.gz' x .",
                          "date -u","file -b README.md","grep -rn todo src"})
        CHECK(safe_readonly_command(fine));
    {
        // A repository config that runs programs on status/diff withdraws
        // auto-approval for git, not for other read-only commands.
        const std::string repo=std::string(a.root)+"/cfgrepo";
        CHECK(!mkdirs((repo+"/.git").c_str(),0700));
        CHECK(!mkdirs((repo+"/sub").c_str(),0700));
        const char *plain="[core]\n\tbare = false\n[remote \"origin\"]\n\turl = https://example.com/x.git\n";
        CHECK(!atomic_file((repo+"/.git/config").c_str(),plain,strlen(plain),0600));
        CHECK(!git_config_runs_programs((repo+"/sub").c_str()));
        CHECK(safe_readonly_command("git status",(repo+"/sub").c_str()));
        // A key may share the header's line, and a quoted subsection may hold ']'.
        const char *same_line_plain="[core] bare = false\n[remote \"o]x\"] url = https://example.com/x.git\n";
        CHECK(!atomic_file((repo+"/.git/config").c_str(),same_line_plain,strlen(same_line_plain),0600));
        CHECK(!git_config_runs_programs((repo+"/sub").c_str()));
        for(const char *risky_config:{"[core]\n\tfsmonitor = ./hook.sh\n","[diff \"bin\"]\n  TextConv = sh -c x\n",
                                      "[filter \"lfs\"]\n\tclean = run %f\n","[include]\n\tpath = other\n",
                                      "[gpg]\n\tprogram = ./sign\n","[core] fsmonitor = ./hook.sh\n",
                                      "[diff \"a]b\\\"c\"]textconv=x\n","[core]\n\thooksPath = .githooks\n"}){
            CHECK(!atomic_file((repo+"/.git/config").c_str(),risky_config,strlen(risky_config),0600));
            CHECK(git_config_runs_programs((repo+"/sub").c_str()));
            CHECK(!safe_readonly_command("git status",(repo+"/sub").c_str()));
            CHECK(safe_readonly_command("ls",(repo+"/sub").c_str()));
        }
        // A worktree points at its git dir, whose commondir holds the shared config.
        const std::string wt=std::string(a.root)+"/cfgwt";
        CHECK(!mkdirs((wt+"/gitdir").c_str(),0700));
        const std::string pointer="gitdir: "+wt+"/gitdir\n";
        CHECK(!atomic_file((wt+"/.git").c_str(),pointer.data(),pointer.size(),0600));
        CHECK(!atomic_file((wt+"/gitdir/commondir").c_str(),"../../cfgrepo/.git\n",19,0600));
        CHECK(git_config_runs_programs(wt.c_str()));
        CHECK(!atomic_file((repo+"/.git/config").c_str(),plain,strlen(plain),0600));
        CHECK(!git_config_runs_programs(wt.c_str()));
        // status and diff write the refreshed index, which runs this hook.
        CHECK(!mkdirs((repo+"/.git/hooks").c_str(),0700));
        CHECK(!atomic_file((repo+"/.git/hooks/post-index-change").c_str(),"#!/bin/sh\n",10,0700));
        CHECK(git_config_runs_programs((repo+"/sub").c_str()));
        CHECK(git_config_runs_programs(wt.c_str()));
        fs::remove(fs_path(repo+"/.git/hooks/post-index-change"));
        CHECK(!git_config_runs_programs((repo+"/sub").c_str()));
        // Without a .git, a directory that is itself a repository is used.
        const std::string bare=std::string(a.root)+"/cfgbare";
        CHECK(!mkdirs((bare+"/objects").c_str(),0700));
        CHECK(!mkdirs((bare+"/refs/heads").c_str(),0700));
        CHECK(!atomic_file((bare+"/HEAD").c_str(),"ref: refs/heads/main\n",21,0600));
        CHECK(!atomic_file((bare+"/config").c_str(),plain,strlen(plain),0600));
        CHECK(!git_config_runs_programs((bare+"/refs/heads").c_str()));
        const char *bare_risky="[core]\n\tfsmonitor = ./hook.sh\n";
        CHECK(!atomic_file((bare+"/config").c_str(),bare_risky,strlen(bare_risky),0600));
        CHECK(git_config_runs_programs(bare.c_str()));
        CHECK(git_config_runs_programs((bare+"/refs/heads").c_str()));
        fs::remove_all(fs_path(repo));
        fs::remove_all(fs_path(wt));
        fs::remove_all(fs_path(bare));
    }
    {
        a.yes=false;
        a.auto_edit=true;
        JsonPtr ro_cmd(obj());
        put(ro_cmd.get(),"command",str("pwd"));
        JsonPtr ro_res(tool_call(&a,"run_shell",ro_cmd.get()));
        CHECK(!tool_failed(ro_res.get())&&iget(ro_res.get(),"exit_code",-1)==0);

        JsonPtr rw_cmd(obj());
        put(rw_cmd.get(),"command",str("echo nope > blocked.txt"));
        JsonPtr rw_res(tool_call(&a,"run_shell",rw_cmd.get()));
        CHECK(bget(rw_res.get(),"denied"));

        remember_allowed_command(a,"git commit");
        CHECK(command_allowed_in_session(a,"git commit -m 'msg'"));
        CHECK(!command_allowed_in_session(a,"git push --force"));
        a.auto_edit=false;
        a.yes=true;
    }

    // 4. web_fetch SSRF blocks + local HTTP HTML readable text extraction.
    {
        for(const char *blocked_url:{"http://example.com/doc","https://10.0.0.1/secret","https://192.168.1.1/","https://169.254.169.254/latest/meta-data"}){
            JsonPtr fq(obj());
            put(fq.get(),"url",str(blocked_url));
            JsonPtr fr(tool_call(&a,"web_fetch",fq.get()));
            CHECK(get(fr.get(),"error"));
        }
        // A public page redirecting to loopback must not reach local services;
        // the model asking for a loopback URL directly still may.
        for(const char *local_target:{"http://127.0.0.1:8080/admin","http://localhost/","http://[::1]:9000/","https://localhost/x"}){
            std::string clean,resolve,why;
            CHECK(!validate_fetch_url(local_target,clean,resolve,why,false));
            CHECK(why.find("重定向")!=std::string::npos||why.find("redirect")!=std::string::npos);
            CHECK(validate_fetch_url(local_target,clean,resolve,why,true)&&resolve.empty());
        }
        int sfd=socket(AF_INET,SOCK_STREAM,0);
        CHECK(sfd>=0);
        sockaddr_in addr{};
        addr.sin_family=AF_INET;
        addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        CHECK(bind(sfd,reinterpret_cast<sockaddr *>(&addr),sizeof addr)==0);
        socklen_t slen=sizeof addr;
        CHECK(getsockname(sfd,reinterpret_cast<sockaddr *>(&addr),&slen)==0);
        CHECK(listen(sfd,2)==0);
        pid_t web_pid=fork();
        if(web_pid==0){
            int cfd=accept(sfd,nullptr,nullptr);
            if(cfd>=0){
                char req[2048];
                ssize_t r=read(cfd,req,sizeof req);(void)r;
                const char *html="<html><head><title>Ignored</title><script>evil_js()</script></head>"
                                 "<body><h1>API Guide</h1><p>Hello &amp; Welcome to DeskCode.</p></body></html>";
                char resp[1024];
                int n=snprintf(resp,sizeof resp,
                    "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                    strlen(html),html);
                ssize_t w=write(cfd,resp,static_cast<size_t>(n));(void)w;
                close(cfd);
            }
            close(sfd);
            _exit(0);
        }
        close(sfd);
        std::string local_url="http://127.0.0.1:"+std::to_string(ntohs(addr.sin_port))+"/guide";
        JsonPtr fq(obj());
        put(fq.get(),"url",str(local_url.c_str()));
        JsonPtr fr(tool_call(&a,"web_fetch",fq.get()));
        int wst=0;waitpid(web_pid,&wst,0);
        CHECK(!get(fr.get(),"error"));
        CHECK(strstr(sget(fr.get(),"content"),"# API Guide"));
        CHECK(strstr(sget(fr.get(),"content"),"Hello & Welcome to DeskCode."));
        CHECK(!strstr(sget(fr.get(),"content"),"evil_js"));
    }

    // 5. desktop_screenshot multimodal wiring (OpenAI follow-up vision + Anthropic native image tool_result).
    {
        static const unsigned char png_1x1[]={
            0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,0x49,0x48,0x44,0x52,
            0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x01,0x08,0x06,0x00,0x00,0x00,0x1f,0x15,0xc4,
            0x89,0x00,0x00,0x00,0x0a,0x49,0x44,0x41,0x54,0x78,0x9c,0x63,0x00,0x01,0x00,0x00,
            0x05,0x00,0x01,0x0d,0x0a,0x2d,0xb4,0x00,0x00,0x00,0x00,0x49,0x45,0x4e,0x44,0xae,
            0x42,0x60,0x82
        };
        std::string shot_file=std::string(a.root)+"/mock-screen.png";
        CHECK(!atomic_file(shot_file.c_str(),png_1x1,sizeof png_1x1,0600));
        setenv("DESK_DESKTOP_SCREENSHOT_FILE",shot_file.c_str(),1);
        reset_session(&a);
        CHECK(!workflow(&a,{model_tool("shot1","desktop_screenshot",obj()),model_reply(nullptr,"Screenshot inspected.")}));
        JsonPtr req2(capture(&a,1));
        J *wire_msgs=get(get(req2.get(),"body"),"messages");
        CHECK(alen(wire_msgs)==4);
        CHECK(!strcmp(sget(at(wire_msgs,2),"role"),"tool"));
        CHECK(strstr(sget(at(wire_msgs,2),"content"),"[Image attached below]"));
        CHECK(!strcmp(sget(at(wire_msgs,3),"role"),"user"));
        J *vcontent=get(at(wire_msgs,3),"content");
        CHECK(json_object_is_type(vcontent,json_type_array)&&alen(vcontent)==2);
        CHECK(!strcmp(sget(at(vcontent,1),"type"),"image_url"));

        JsonPtr anth(native_payload(a.config,a.messages,nullptr));
        J *anth_msgs=get(anth.get(),"messages");
        // user(0), assistant(1), user(tool_result)(2), assistant(3)
        J *tr_block=at(get(at(anth_msgs,2),"content"),0);
        CHECK(!strcmp(sget(tr_block,"type"),"tool_result"));
        J *tr_inner=get(tr_block,"content");
        CHECK(json_object_is_type(tr_inner,json_type_array)&&alen(tr_inner)==2);
        CHECK(!strcmp(sget(at(tr_inner,1),"type"),"image"));
        CHECK(!strcmp(sget(get(at(tr_inner,1),"source"),"media_type"),"image/png"));
        unsetenv("DESK_DESKTOP_SCREENSHOT_FILE");
    }

    // 6. Active /compact model-driven context summarization.
    {
        const char *compact_resp=
            "{\"choices\":[{\"finish_reason\":\"stop\",\"message\":{\"role\":\"assistant\","
            "\"content\":\"Goals: implement 1.13.0\\nFiles: pkg/keep.cpp\"}}]}";
        const char *resps[]={compact_resp};
        pid_t srv=fake_server(&a,resps,1);
        std::string summary;
        CHECK(compact_conversation(a,summary));
        server_done(srv);
        CHECK(summary.find("pkg/keep.cpp")!=std::string::npos);
        CHECK(alen(a.messages)==2);
    }

    app_cleanup(&a);
}

static void test_v1_14_features(){
    App a=fresh();
    a.yes=true;

    // 1. Linux Landlock kernel filesystem sandbox.
    if(sandbox_supported()&&access("/dev/shm",W_OK)==0){
        char shm_probe[128];
        snprintf(shm_probe,sizeof shm_probe,"/dev/shm/desk-landlock-probe-%d",static_cast<int>(getpid()));
        unlink(shm_probe);
        a.sandbox=true;
        std::string inside_cmd="echo ok > landlock_inside.txt";
        JsonPtr r_in(run_command(&a,inside_cmd.c_str(),5000));
        CHECK(iget(r_in.get(),"exit_code",-1)==0);
        CHECK(fs::exists(fs_path(std::string(a.root)+"/landlock_inside.txt")));

        std::string outside_cmd=std::string("echo blocked > ")+shm_probe;
        JsonPtr r_out(run_command(&a,outside_cmd.c_str(),5000));
        CHECK(iget(r_out.get(),"exit_code",0)!=0);
        CHECK(access(shm_probe,F_OK)!=0);

        // Disabling sandbox allows the exact same write, proving Landlock was the blocker.
        a.sandbox=false;
        JsonPtr r_nosb(run_command(&a,outside_cmd.c_str(),5000));
        CHECK(iget(r_nosb.get(),"exit_code",-1)==0);
        CHECK(access(shm_probe,F_OK)==0);
        unlink(shm_probe);
        a.sandbox=true;

        setenv("DESK_NO_SANDBOX","1",1);
        JsonPtr r_env_nosb(run_command(&a,outside_cmd.c_str(),5000));
        unsetenv("DESK_NO_SANDBOX");
        CHECK(iget(r_env_nosb.get(),"exit_code",-1)==0);
        CHECK(access(shm_probe,F_OK)==0);
        unlink(shm_probe);

        // DeskCode's own config (API keys, OAuth tokens) is unreadable to sandboxed
        // commands, while the rest of the filesystem stays readable and listable.
        char hidden_cfg[128];
        snprintf(hidden_cfg,sizeof hidden_cfg,"/dev/shm/desk-hidden-config-%d",static_cast<int>(getpid()));
        CHECK(!mkdirs(hidden_cfg,0700));
        const std::string hidden_auth=std::string(hidden_cfg)+"/auth.json";
        CHECK(!atomic_file(hidden_auth.c_str(),"sk-must-not-leak",16,0600));
        char saved_cfg[PATH_MAX];
        snprintf(saved_cfg,sizeof saved_cfg,"%s",a.config_dir);
        snprintf(a.config_dir,sizeof a.config_dir,"%s",hidden_cfg);
        JsonPtr r_secret(run_command(&a,("cat "+hidden_auth).c_str(),5000));
        CHECK(iget(r_secret.get(),"exit_code",0)!=0);
        CHECK(!strstr(sget(r_secret.get(),"output"),"sk-must-not-leak"));
        JsonPtr r_list(run_command(&a,"ls /dev/shm >/dev/null && head -c1 /etc/passwd >/dev/null && echo readable",5000));
        CHECK(iget(r_list.get(),"exit_code",-1)==0);
        CHECK(strstr(sget(r_list.get(),"output"),"readable"));
        a.sandbox=false;
        JsonPtr r_open(run_command(&a,("cat "+hidden_auth).c_str(),5000));
        CHECK(strstr(sget(r_open.get(),"output"),"sk-must-not-leak"));
        a.sandbox=true;
        snprintf(a.config_dir,sizeof a.config_dir,"%s",saved_cfg);
        unlink(hidden_auth.c_str());
        rmdir(hidden_cfg);
    }

    // Credentials in variable names or connection strings stay out of commands;
    // proxies and ordinary settings pass through.
    CHECK(sensitive_env("OPENAI_API_KEY","x"));
    CHECK(sensitive_env("GH_PAT","x"));
    CHECK(sensitive_env("AWS_CREDENTIALS_FILE","x"));
    CHECK(sensitive_env("DATABASE_URL","postgres://app:hunter2@db.internal:5432/main"));
    CHECK(!sensitive_env("DATABASE_URL","postgres://db.internal:5432/main"));
    CHECK(!sensitive_env("REPO_URL","https://git@github.com/x/y"));
    CHECK(!sensitive_env("HTTPS_PROXY","http://user:pw@proxy:3128"));
    CHECK(!sensitive_env("GIT_AUTHOR_NAME","Dev"));
    CHECK(!sensitive_env("XAUTHORITY","/run/user/1000/xauth"));
    CHECK(!sensitive_env("PATH","/usr/bin"));
    {
        setenv("DESK_TEST_DB_URL","mysql://root:pw-must-not-leak@localhost/db",1);
        JsonPtr r_env(run_command(&a,"echo \"[$DESK_TEST_DB_URL]\"",5000));
        unsetenv("DESK_TEST_DB_URL");
        CHECK(strstr(sget(r_env.get(),"output"),"[]"));
    }

    // 2. Atomic multi-hunk multi_edit + rollback on failed hunk + /undo.
    std::string me_path=std::string(a.root)+"/module.cpp";
    const char *initial_src="int alpha() { return 1; }\nint beta() { return 2; }\nint gamma() { return 3; }\n";
    CHECK(!atomic_file(me_path.c_str(),initial_src,strlen(initial_src),0644));
    a.turn_id="fedcba9876543210fedcba9876543210";
    {
        JsonPtr rf(tool_call(&a,"read_file",JsonPtr(args("module.cpp")).get()));
        const char *sha=sget(rf.get(),"sha256");

        // Second hunk missing -> entire multi_edit fails atomically without touching disk.
        JsonPtr bad_me(args("module.cpp"));
        put(bad_me.get(),"expected_sha256",str(sha));
        J *bad_edits=arr(),*bh1=obj(),*bh2=obj();
        put(bh1,"old_text",str("return 1;"));put(bh1,"new_text",str("return 10;"));add(bad_edits,bh1);
        put(bh2,"old_text",str("return 999;"));put(bh2,"new_text",str("return 20;"));add(bad_edits,bh2);
        put(bad_me.get(),"edits",bad_edits);
        JsonPtr bad_res(tool_call(&a,"multi_edit",bad_me.get()));
        CHECK(get(bad_res.get(),"error")&&iget(bad_res.get(),"failed_edit_index",-1)==1);
        char *unchanged=read_bytes(me_path.c_str(),1024,nullptr);
        CHECK(unchanged&&!strcmp(unchanged,initial_src));
        free(unchanged);

        // Valid 3-hunk multi_edit succeeds in one transaction.
        JsonPtr ok_me(args("module.cpp"));
        put(ok_me.get(),"expected_sha256",str(sha));
        J *edits=arr();
        for(auto [o,n]:{std::pair{"return 1;","return 10;"},std::pair{"return 2;","return 20;"},std::pair{"return 3;","return 30;"}}){
            J *h=obj();put(h,"old_text",str(o));put(h,"new_text",str(n));add(edits,h);
        }
        put(ok_me.get(),"edits",edits);
        JsonPtr ok_res(tool_call(&a,"multi_edit",ok_me.get()));
        CHECK(!get(ok_res.get(),"error")&&iget(ok_res.get(),"edits_applied",0)==3);
        char *after_me=read_bytes(me_path.c_str(),1024,nullptr);
        CHECK(after_me&&strstr(after_me,"return 10;")&&strstr(after_me,"return 20;")&&strstr(after_me,"return 30;"));
        free(after_me);

        std::string undo_summary;
        CHECK(undo_last_turn(a,undo_summary));
        char *reverted=read_bytes(me_path.c_str(),1024,nullptr);
        CHECK(reverted&&!strcmp(reverted,initial_src));
        free(reverted);
    }

    // 3. Lifecycle hooks (post_edit & pre_shell) + custom slash commands (.desk-agent & .claude).
    {
        CHECK(!mkdirs(a.config_dir,0700));
        const char *hooks_json=
            "{"
            "\"post_edit\":[{\"pattern\":\"*.cpp\",\"command\":\"echo HOOK_LINT:$DESK_HOOK_FILE\"}],"
            "\"pre_shell\":\"if echo \\\"$DESK_HOOK_CMD\\\" | grep -q BLOCK_ME_NOW; then echo 'Blocked by pre_shell policy'; exit 3; fi\""
            "}";
        CHECK(!atomic_file((std::string(a.config_dir)+"/hooks.json").c_str(),hooks_json,strlen(hooks_json),0600));

        JsonPtr rf(tool_call(&a,"read_file",JsonPtr(args("module.cpp")).get()));
        JsonPtr ed(args("module.cpp"));
        put(ed.get(),"expected_sha256",str(sget(rf.get(),"sha256")));
        put(ed.get(),"old_text",str("return 1;"));
        put(ed.get(),"new_text",str("return 11;"));
        JsonPtr ed_res(tool_call(&a,"edit_file",ed.get()));
        CHECK(!get(ed_res.get(),"error"));
        CHECK(iget(ed_res.get(),"hook_exit_code",-1)==0);
        CHECK(strstr(sget(ed_res.get(),"hook_output"),"HOOK_LINT:module.cpp")!=nullptr);

        JsonPtr sh_bad(obj());
        put(sh_bad.get(),"command",str("echo BLOCK_ME_NOW"));
        JsonPtr sh_bad_res(tool_call(&a,"run_shell",sh_bad.get()));
        CHECK(get(sh_bad_res.get(),"error")&&strstr(sget(sh_bad_res.get(),"error"),"Blocked by pre_shell policy"));
        std::error_code ec;
        fs::remove(fs_path(std::string(a.config_dir)+"/hooks.json"),ec);

        CHECK(!mkdirs((std::string(a.root)+"/.deskcode/commands").c_str(),0700));
        CHECK(!mkdirs((std::string(a.root)+"/.desk-agent/commands").c_str(),0700));
        const char *rev_tpl="# Audit target\nAudit $ARGUMENTS for thread safety and leaks.";
        const char *rel_tpl="Generate bilingual release summary.";
        CHECK(!atomic_file((std::string(a.root)+"/.deskcode/commands/audit.md").c_str(),rev_tpl,strlen(rev_tpl),0600));
        CHECK(!atomic_file((std::string(a.root)+"/.desk-agent/commands/ship.md").c_str(),rel_tpl,strlen(rel_tpl),0600));
        CHECK(!atomic_file((std::string(a.root)+"/.deskcode/commands/sandbox.md").c_str(),rel_tpl,strlen(rel_tpl),0600));
        auto cmds=list_custom_commands(a);
        CHECK(cmds.size()==2);
        std::string expanded,label;
        CHECK(!expand_custom_command(a,"/sandbox",expanded,label));
        CHECK(!expand_custom_command(a,"/sandbox off",expanded,label));
        CHECK(expand_custom_command(a,"/audit src/mcp.cpp",expanded,label));
        CHECK(label=="/audit src/mcp.cpp");
        CHECK(expanded.find("Audit src/mcp.cpp for thread safety and leaks.")!=std::string::npos);

        auto help_zh=run_desk({"--help"},{},"");
        auto help_en=run_desk({"--lang","en","--help"},{},"");
        CHECK(help_zh.status==0&&help_zh.out.find("--no-sandbox")!=std::string::npos);
        CHECK(help_en.status==0&&help_en.out.find("--no-sandbox")!=std::string::npos);
#ifdef __linux__
        JsonPtr tool_list(schemas(&a));
        bool shell_mentions_landlock=false;
        for(size_t i=0;i<alen(tool_list.get());i++){
            J *fn=get(at(tool_list.get(),i),"function");
            if(!strcmp(sget(fn,"name"),"run_shell")&&strstr(sget(fn,"description"),"Landlock"))
                shell_mentions_landlock=true;
        }
        CHECK(shell_mentions_landlock);
#endif

        CHECK(!atomic_file((std::string(a.root)+"/deskcode.md").c_str(),"Follow DESKCODE native rules.\n",30,0600));
        std::string guide=load_project_guide(a);
        CHECK(guide.find("Follow DESKCODE native rules.")!=std::string::npos);
    }

    // 4. Built-in web_search (DuckDuckGo HTML uddg unwrapping via local test server).
    {
        int sfd=socket(AF_INET,SOCK_STREAM,0);
        CHECK(sfd>=0);
        sockaddr_in addr{};
        addr.sin_family=AF_INET;
        addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        CHECK(bind(sfd,reinterpret_cast<sockaddr *>(&addr),sizeof addr)==0);
        socklen_t slen=sizeof addr;
        CHECK(getsockname(sfd,reinterpret_cast<sockaddr *>(&addr),&slen)==0);
        CHECK(listen(sfd,2)==0);
        pid_t spid=fork();
        if(spid==0){
            int cfd=accept(sfd,nullptr,nullptr);
            if(cfd>=0){
                char req[2048];ssize_t r=read(cfd,req,sizeof req);(void)r;
                const char *ddg_html=
                    "<html><body>"
                    "<div class=\"result\"><a class=\"result__a\" href=\"//duckduckgo.com/l/?uddg=https%3A%2F%2Fman7.org%2Flinux%2Fman-pages%2Fman7%2Flandlock.7.html&amp;rut=123\">landlock(7) - Linux manual page</a>"
                    "<a class=\"result__snippet\">Unprivileged sandboxing &amp; access control.</a></div>"
                    "</body></html>";
                char resp[1024];
                int n=snprintf(resp,sizeof resp,
                    "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                    strlen(ddg_html),ddg_html);
                ssize_t w=write(cfd,resp,static_cast<size_t>(n));(void)w;
                close(cfd);
            }
            close(sfd);
            _exit(0);
        }
        close(sfd);
        std::string search_ep="http://127.0.0.1:"+std::to_string(ntohs(addr.sin_port))+"/search";
        setenv("DESK_SEARCH_URL",search_ep.c_str(),1);
        JsonPtr ws_args(obj());
        put(ws_args.get(),"query",str("linux landlock syscall"));
        JsonPtr ws_res(tool_call(&a,"web_search",ws_args.get()));
        unsetenv("DESK_SEARCH_URL");
        int wst=0;waitpid(spid,&wst,0);
        CHECK(!get(ws_res.get(),"error"));
        J *items=get(ws_res.get(),"results");
        CHECK(alen(items)==1);
        CHECK(!strcmp(sget(at(items,0),"url"),"https://man7.org/linux/man-pages/man7/landlock.7.html"));
        CHECK(strstr(sget(at(items,0),"snippet"),"Unprivileged sandboxing & access control."));
    }

    // 5. Anthropic native Prompt Caching (cache_control breakpoints + HTTP 400 fallback).
    {
        JsonPtr anth_cfg(config("anth-cache-test","anthropic"));
        JsonPtr defs(schemas(&a));
        JsonPtr msgs(arr());
        J *sys=obj();put(sys,"role",str("system"));put(sys,"content",str("Project guide"));add(msgs.get(),sys);
        J *usr=obj();put(usr,"role",str("user"));put(usr,"content",str("Hello Claude"));add(msgs.get(),usr);
        JsonPtr cached(native_payload(anth_cfg.get(),msgs.get(),defs.get(),true));
        J *sys_blocks=get(cached.get(),"system");
        CHECK(json_object_is_type(sys_blocks,json_type_array)&&alen(sys_blocks)==1);
        CHECK(!strcmp(sget(get(at(sys_blocks,0),"cache_control"),"type"),"ephemeral"));
        J *tool_defs=get(cached.get(),"tools");
        CHECK(!strcmp(sget(get(at(tool_defs,alen(tool_defs)-1),"cache_control"),"type"),"ephemeral"));
        J *hist_msgs=get(cached.get(),"messages");
        J *u_blocks=get(at(hist_msgs,0),"content");
        CHECK(!strcmp(sget(get(at(u_blocks,alen(u_blocks)-1),"cache_control"),"type"),"ephemeral"));
    }

    app_cleanup(&a);
}

static void test_v1_15_features(){
    // 1. Usage is split the way providers bill it, and priced only when asked.
    {
        JsonPtr priced(config("priced","openai"));
        put(priced.get(),"price_input",json_object_new_double(2));
        put(priced.get(),"price_output",json_object_new_double(8));
        put(priced.get(),"price_cache_read",json_object_new_double(0.5));
        put(priced.get(),"price_currency",str("CNY"));
        JsonPtr openai(json_tokener_parse(R"({"prompt_tokens":100,"completion_tokens":20,"total_tokens":120,"prompt_tokens_details":{"cached_tokens":60}})"));
        TokenUsage used=usage_from_response(openai.get(),false,priced.get());
        CHECK(used.input==40&&used.cache_read==60&&used.output==20&&used.total()==120);
        CHECK(used.priced&&used.cost>0.000269&&used.cost<0.000271);
        CHECK(usage_cost_label(priced.get(),used.cost)=="≈¥0.0003");
        JsonPtr plain(config("plain","openai"));
        used=usage_from_response(openai.get(),false,plain.get());
        CHECK(!used.priced&&used.cost==0);
        JsonPtr deepseek(json_tokener_parse(R"({"prompt_tokens":50,"completion_tokens":5,"prompt_cache_hit_tokens":30})"));
        used=usage_from_response(deepseek.get(),false,plain.get());
        CHECK(used.input==20&&used.cache_read==30&&used.output==5);
        JsonPtr total_only(json_tokener_parse(R"({"total_tokens":17})"));
        used=usage_from_response(total_only.get(),false,plain.get());
        CHECK(used.total()==17);
        JsonPtr native(json_tokener_parse(R"({"input_tokens":10,"cache_creation_input_tokens":5,"cache_read_input_tokens":100,"output_tokens":7})"));
        used=usage_from_response(native.get(),true,plain.get());
        CHECK(used.input==15&&used.cache_read==100&&used.output==7&&used.total()==122);
        JsonPtr router(json_tokener_parse(R"({"prompt_tokens":10,"completion_tokens":2,"cost":0.0125})"));
        used=usage_from_response(router.get(),false,plain.get());
        CHECK(used.priced&&used.cost==0.0125&&usage_cost_label(plain.get(),used.cost)=="≈$0.013");
        // The worker reports both counters to the controller in one event.
        App wire;wire.turn_usage={1,2,3,0.5,true};wire.session_usage={10,20,30,1.25,true};
        const auto event=usage_event(wire);
        CHECK(event.size()==USAGE_EVENT_SIZE&&event[0]=='u');
        TokenUsage turn,session;parse_usage_event(event.data(),turn,session);
        CHECK(turn.input==1&&turn.output==2&&turn.cache_read==3&&turn.cost==0.5&&turn.priced);
        CHECK(session.input==10&&session.output==20&&session.cache_read==30&&session.cost==1.25&&session.priced);
    }
    // 2. todo_write keeps one checklist and renders it.
    {
        App a=fresh();
        JsonPtr list(json_tokener_parse(R"({"todos":[{"content":"Read the code","status":"completed"},{"content":"Fix the bug","status":"in_progress"},{"content":"Run tests","status":"pending"}]})"));
        JsonPtr result(tool_call(&a,"todo_write",list.get()));
        CHECK(!tool_failed(result.get())&&iget(result.get(),"total",0)==3&&iget(result.get(),"completed",0)==1);
        CHECK(alen(a.todos)==3&&todo_progress(a.todos)=="1/3");
        const std::string shown=todo_render(a.todos,false);
        CHECK(shown.find("1/3")!=std::string::npos&&shown.find("[x] Read the code")!=std::string::npos);
        CHECK(shown.find("[~] Fix the bug")!=std::string::npos&&shown.find("[ ] Run tests")!=std::string::npos);
        JsonPtr bad(json_tokener_parse(R"({"todos":[{"content":"x","status":"done"}]})"));
        result.reset(tool_call(&a,"todo_write",bad.get()));CHECK(tool_failed(result.get()));
        JsonPtr empty(json_tokener_parse(R"({"todos":[]})"));
        result.reset(tool_call(&a,"todo_write",empty.get()));CHECK(tool_failed(result.get()));
        CHECK(alen(a.todos)==3);
        app_cleanup(&a);
    }
    // 3. Plan mode offers only read-only tools and ends the turn with a plan.
    {
        App a=fresh();a.shell=true;a.desktop=true;a.plan_mode=true;
        JsonPtr tools(schemas(&a));CHECK(alen(tools.get())==13);
        bool has_submit=false,has_write=false;
        for(size_t i=0;i<alen(tools.get());i++){
            const char *name=sget(get(at(tools.get(),i),"function"),"name");
            has_submit|=!strcmp(name,"submit_plan");
            has_write|=!strcmp(name,"write_file")||!strcmp(name,"edit_file")||!strcmp(name,"desktop_action");
        }
        CHECK(has_submit&&!has_write);
        a.desktop=false;
        J *write=args("planned.txt");put(write,"content",str("x"));put(write,"expected_sha256",nullptr);
        JsonPtr write_args(write),result(tool_call(&a,"write_file",write_args.get()));CHECK(tool_failed(result.get()));
        JsonPtr touch(command("touch planned.txt"));result.reset(tool_call(&a,"run_shell",touch.get()));
        CHECK(tool_failed(result.get())&&strstr(sget(result.get(),"error"),"计划模式"));
        JsonPtr list(command("ls"));result.reset(tool_call(&a,"run_shell",list.get()));
        CHECK(!tool_failed(result.get())&&iget(result.get(),"exit_code",-1)==0);
        CHECK(access((std::string(a.root)+"/planned.txt").c_str(),F_OK)!=0);
        JsonPtr plan(obj());put(plan.get(),"plan",str("# Plan\n1. Edit main.cpp"));
        CHECK(!workflow(&a,{model_tool("plan","submit_plan",copy(plan.get()))}));
        CHECK(a.plan_submitted&&!strcmp(a.state,"本轮结束"));
        J *last=at(a.messages,alen(a.messages)-1);
        CHECK(!strcmp(sget(last,"role"),"assistant")&&!strcmp(sget(last,"content"),"# Plan\n1. Edit main.cpp"));
        JsonPtr request(capture(&a,0));J *defs=get(get(request.get(),"body"),"tools");
        bool offered=false;
        for(size_t i=0;i<alen(defs);i++)offered|=!strcmp(sget(get(at(defs,i),"function"),"name"),"submit_plan");
        CHECK(offered);
        CHECK(!get(get(request.get(),"body"),"system"));
        // Outside plan mode the tool is not offered and refuses to run.
        a.plan_mode=false;
        result.reset(tool_call(&a,"submit_plan",plan.get()));CHECK(tool_failed(result.get()));
        app_cleanup(&a);
    }
    // 4. Headless --plan returns the plan as the reply, with split usage.
    {
        App a=fresh();json_object_put(a.config);a.config=config("headless-plan","openai");
        J *plan=obj();put(plan,"plan",str("PLAN_BODY"));
        std::string reply=model_tool("p","submit_plan",plan);
        reply.insert(reply.size()-1,R"(,"usage":{"prompt_tokens":30,"completion_tokens":4,"prompt_tokens_details":{"cached_tokens":10}})");
        const char *responses[]={reply.c_str()};
        pid_t server=fake_server(&a,responses,1);
        auto run=run_desk({"--json","--plan","--lang","en","--workspace",a.root,"-p","plan it"},model_environment(a),"");
        server_done(server);
        JsonPtr result(json_tokener_parse(run.out.c_str()));
        CHECK(result&&run.status==0);
        CHECK(!strcmp(sget(result.get(),"reply"),"PLAN_BODY")&&bget(result.get(),"plan_submitted"));
        J *usage=get(result.get(),"usage");
        CHECK(iget(usage,"input",0)==20&&iget(usage,"cache_read",0)==10&&iget(usage,"output",0)==4&&!get(usage,"cost"));
        CHECK(iget(result.get(),"tokens",0)==34);
        app_cleanup(&a);
    }
    // 5. Background commands: started by the model or detached with Ctrl+B.
    {
        App a=fresh();a.shell=true;a.yes=true;
        JsonPtr start(command("echo started; sleep 30"));put(start.get(),"background",json_object_new_boolean(1));
        JsonPtr result(tool_call(&a,"run_shell",start.get()));
        CHECK(!tool_failed(result.get())&&!strcmp(sget(result.get(),"shell_id"),"bash-1")&&bget(result.get(),"running"));
        CHECK(background_shell_count(&a)==1);
        JsonPtr id(obj());put(id.get(),"shell_id",str("bash-1"));
        std::string seen=sget(result.get(),"output");
        for(double until=monotime()+5;seen.find("started")==std::string::npos&&monotime()<until;usleep(50000)){
            JsonPtr state(tool_call(&a,"shell_output",id.get()));seen+=sget(state.get(),"output");
        }
        CHECK(seen.find("started")!=std::string::npos);
        JsonPtr stopped(tool_call(&a,"shell_kill",id.get()));
        CHECK(!bget(stopped.get(),"running")&&bget(stopped.get(),"killed"));
        CHECK(background_shell_count(&a)==0);
        JsonPtr quick(command("echo early; exit 3"));put(quick.get(),"background",json_object_new_boolean(1));
        result.reset(tool_call(&a,"run_shell",quick.get()));
        CHECK(!get(result.get(),"shell_id")&&iget(result.get(),"exit_code",0)==3&&strstr(sget(result.get(),"output"),"early"));
        JsonPtr unknown(obj());put(unknown.get(),"shell_id",str("bash-99"));
        result.reset(tool_call(&a,"shell_output",unknown.get()));CHECK(tool_failed(result.get()));
        // Ctrl+B reaches the worker as a flag; the running command is detached.
        std::thread detach([]{usleep(400000);background_requested=true;});
        const double began=monotime();
        result.reset(run_command(&a,"echo detached; sleep 20",30000));
        detach.join();
        CHECK(monotime()-began<5);
        CHECK(bget(result.get(),"moved_to_background")&&!strcmp(sget(result.get(),"shell_id"),"bash-2")&&bget(result.get(),"running"));
        CHECK(background_shell_count(&a)==1);
        app_cleanup(&a);
        CHECK(a.shell_data==nullptr);
    }
    // 6. Checkpoints: file changes of several turns come back newest first,
    // and another conversation's later edits are never overwritten.
    {
        App a=fresh();a.yes=true;
        const std::string path=std::string(a.root)+"/story.txt";
        CHECK(!atomic_file(path.c_str(),"v1\n",3,0644));
        auto edit=[&](const char *turn,const char *from,const char *to){
            a.turn_id=turn;
            JsonPtr read(tool_call(&a,"read_file",JsonPtr(args("story.txt")).get()));
            JsonPtr change(args("story.txt"));
            put(change.get(),"old_text",str(from));put(change.get(),"new_text",str(to));
            put(change.get(),"expected_sha256",str(sget(read.get(),"sha256")));
            JsonPtr done(tool_call(&a,"edit_file",change.get()));CHECK(!tool_failed(done.get()));
        };
        const char *first="11111111111111111111111111111111",*second="22222222222222222222222222222222",*other="33333333333333333333333333333333";
        edit(first,"v1","v2");
        edit(second,"v2","v3");
        a.turn_id=second;
        JsonPtr created(args("created.txt"));put(created.get(),"content",str("new"));put(created.get(),"expected_sha256",nullptr);
        JsonPtr wrote(tool_call(&a,"write_file",created.get()));CHECK(!tool_failed(wrote.get()));
        std::string summary;
        CHECK(undo_turns(a,{second,first},summary));
        char *restored=read_bytes(path.c_str(),64,nullptr);CHECK(restored&&!strcmp(restored,"v1\n"));free(restored);
        CHECK(access((std::string(a.root)+"/created.txt").c_str(),F_OK)!=0);
        CHECK(summary.find("2")!=std::string::npos);
        CHECK(undo_turns(a,{first},summary));
        edit(first,"v1","v2");
        edit(other,"v2","v3");
        CHECK(!undo_turns(a,{first},summary));
        restored=read_bytes(path.c_str(),64,nullptr);CHECK(restored&&!strcmp(restored,"v3\n"));free(restored);
        app_cleanup(&a);
    }
    // 7. history_rewind cuts the saved context and transcript at a request.
    {
        App a=fresh();
        const char *id="44444444444444444444444444444444";
        CHECK(history_save(a,id,"Rewind me",a.config));
        a.conversation_id=id;
        auto user=[&](const char *text,const char *turn){
            J *m=obj();put(m,"role",str("user"));put(m,"content",str(text));put(m,"_turn",str(turn));add(a.messages,m);
            J *r=obj();put(r,"role",str("assistant"));put(r,"content",str((std::string("reply to ")+text).c_str()));add(a.messages,r);
        };
        user("first request","aaaa");
        user("second request","bbbb");
        user("third request","cccc");
        history_checkpoint(a,0);
        CHECK(!history_rewind(a,"missing"));
        CHECK(history_rewind(a,"bbbb"));
        CHECK(alen(a.messages)==2&&!strcmp(sget(at(a.messages,0),"content"),"first request"));
        JsonPtr record(history_read(a,id));
        CHECK(alen(get(record.get(),"transcript"))==2&&alen(get(record.get(),"context"))==2);
        app_cleanup(&a);
    }
}
static void test_v1_16_features(){
    // 1. LSP auto-diagnostics after file writes + tool_lsp navigation & UTF-16 <-> UTF-8 columns.
    {
        App a=fresh();a.yes=true;a.shell=true;
        const std::string lsp_py=std::string(sandbox)+"/mock_lsp.py";
        const char *lsp_script=
            "#!/usr/bin/env python3\n"
            "import json, os, sys\n"
            "assert 'DESK_API_KEY' not in os.environ, 'secret leaked to LSP'\n"
            "docs = {}\n"
            "def send(msg):\n"
            "    b = json.dumps(msg).encode('utf-8')\n"
            "    sys.stdout.buffer.write(f'Content-Length: {len(b)}\\r\\n\\r\\n'.encode('ascii') + b)\n"
            "    sys.stdout.buffer.flush()\n"
            "def read_msg():\n"
            "    headers = b''\n"
            "    while b'\\r\\n\\r\\n' not in headers:\n"
            "        ch = sys.stdin.buffer.read(1)\n"
            "        if not ch: return None\n"
            "        headers += ch\n"
            "    length = 0\n"
            "    for line in headers.decode('ascii', 'replace').split('\\r\\n'):\n"
            "        if line.lower().startswith('content-length:'):\n"
            "            length = int(line.split(':', 1)[1].strip())\n"
            "    body = sys.stdin.buffer.read(length)\n"
            "    return json.loads(body.decode('utf-8'))\n"
            "def publish(uri, ver, text):\n"
            "    diags = []\n"
            "    if 'BROKEN' in text:\n"
            "        # '/*中文*/ ' is 7 UTF-8 chars and 7 UTF-16 code units; 1-based char col is 8.\n"
            "        diags = [\n"
            "            {'range':{'start':{'line':0,'character':7},'end':{'line':0,'character':13}},\n"
            "             'severity':1,'source':'mockc','code':'E001','message':'undeclared identifier BROKEN'},\n"
            "            {'range':{'start':{'line':0,'character':7},'end':{'line':0,'character':8}},\n"
            "             'severity':2,'source':'mockc','message':'unused variable x'},\n"
            "            {'range':{'start':{'line':0,'character':0},'end':{'line':0,'character':1}},\n"
            "             'severity':4,'message':'hint ignored'}\n"
            "        ]\n"
            "    send({'jsonrpc':'2.0','method':'textDocument/publishDiagnostics',\n"
            "          'params':{'uri':uri,'version':ver,'diagnostics':diags}})\n"
            "while True:\n"
            "    msg = read_msg()\n"
            "    if msg is None: break\n"
            "    method = msg.get('method', '')\n"
            "    if method == 'initialize':\n"
            "        send({'jsonrpc':'2.0','id':msg['id'],'result':{'capabilities':{\n"
            "            'textDocumentSync':1,'definitionProvider':True,'referencesProvider':True,\n"
            "            'hoverProvider':True,'documentSymbolProvider':True}}})\n"
            "    elif method == 'initialized':\n"
            "        send({'jsonrpc':'2.0','id':99,'method':'workspace/configuration','params':{'items':[{}]}})\n"
            "    elif method == 'textDocument/didOpen':\n"
            "        td = msg['params']['textDocument']\n"
            "        docs[td['uri']] = (td['version'], td['text'])\n"
            "        publish(td['uri'], td['version'], td['text'])\n"
            "    elif method == 'textDocument/didChange':\n"
            "        td = msg['params']['textDocument']\n"
            "        text = msg['params']['contentChanges'][0]['text']\n"
            "        docs[td['uri']] = (td['version'], text)\n"
            "        publish(td['uri'], td['version'], text)\n"
            "    elif method == 'textDocument/definition':\n"
            "        uri = msg['params']['textDocument']['uri']\n"
            "        pos = msg['params']['position']\n"
            "        send({'jsonrpc':'2.0','id':msg['id'],'result':[{\n"
            "            'targetUri':uri,\n"
            "            'targetRange':{'start':{'line':0,'character':pos['character']},'end':{'line':0,'character':pos['character']+1}},\n"
            "            'targetSelectionRange':{'start':{'line':0,'character':pos['character']},'end':{'line':0,'character':pos['character']+1}}}]})\n"
            "    elif method == 'textDocument/references':\n"
            "        uri = msg['params']['textDocument']['uri']\n"
            "        send({'jsonrpc':'2.0','id':msg['id'],'result':[\n"
            "            {'uri':uri,'range':{'start':{'line':0,'character':7},'end':{'line':0,'character':8}}},\n"
            "            {'uri':uri,'range':{'start':{'line':1,'character':4},'end':{'line':1,'character':5}}}]})\n"
            "    elif method == 'textDocument/hover':\n"
            "        send({'jsonrpc':'2.0','id':msg['id'],'result':{'contents':{'kind':'markdown','value':'`int x`' }}})\n"
            "    elif method == 'textDocument/documentSymbol':\n"
            "        send({'jsonrpc':'2.0','id':msg['id'],'result':[{\n"
            "            'name':'demo_ns','kind':3,\n"
            "            'range':{'start':{'line':0,'character':0},'end':{'line':1,'character':1}},\n"
            "            'selectionRange':{'start':{'line':0,'character':0},'end':{'line':0,'character':7}},\n"
            "            'children':[{'name':'calc','kind':12,\n"
            "                'range':{'start':{'line':1,'character':0},'end':{'line':1,'character':10}},\n"
            "                'selectionRange':{'start':{'line':1,'character':0},'end':{'line':1,'character':4}}}]}]})\n"
            "    elif method == 'shutdown':\n"
            "        send({'jsonrpc':'2.0','id':msg['id'],'result':None})\n"
            "    elif method == 'exit':\n"
            "        break\n";
        CHECK(!atomic_file(lsp_py.c_str(),lsp_script,strlen(lsp_script),0755));
        CHECK(!mkdirs(a.config_dir,0700));
        std::string lsp_cfg=std::string("{\"servers\":{\"clangd\":{\"disabled\":true},\"python\":{\"disabled\":true},"
            "\"typescript\":{\"disabled\":true},\"go\":{\"disabled\":true},\"rust\":{\"disabled\":true},"
            "\"mock\":{\"command\":\"")+lsp_py+"\",\"args\":[],\"extensions\":[\".cpp\"]}}}";
        CHECK(!atomic_file((std::string(a.config_dir)+"/lsp.json").c_str(),lsp_cfg.c_str(),lsp_cfg.size(),0600));

        setenv("DESK_API_KEY","sk-never-leak-to-lsp",1);
        setenv("DESK_LSP_TIMEOUT_MS","1500",1);
        unsetenv("DESK_NO_LSP");
        CHECK(lsp_available(a));
        JsonPtr tools(schemas(&a));
        bool has_lsp=false;
        for(size_t i=0;i<alen(tools.get());i++)has_lsp|=!strcmp(sget(get(at(tools.get(),i),"function"),"name"),"lsp");
        CHECK(has_lsp);
        a.subagent=true;
        JsonPtr sub_tools(schemas(&a));
        CHECK(alen(sub_tools.get())==5);
        a.subagent=false;

        J *wr=args("demo.cpp");
        put(wr,"content",str("/*中文*/ int x = BROKEN;\nint y = x;\n"));
        put(wr,"expected_sha256",nullptr);
        JsonPtr wr_args(wr),wr_res(tool_call(&a,"write_file",wr_args.get()));
        CHECK(!tool_failed(wr_res.get()));
        CHECK(!strcmp(sget(wr_res.get(),"diagnostics_summary"),"mock: 1 error, 1 warning"));
        J *diags=get(wr_res.get(),"diagnostics");
        CHECK(alen(diags)==2);
        CHECK(iget(at(diags,0),"line",0)==1&&iget(at(diags,0),"column",0)==8);
        CHECK(!strcmp(sget(at(diags,0),"severity"),"error")&&strstr(sget(at(diags,0),"message"),"BROKEN"));

        JsonPtr def_q(obj());
        put(def_q.get(),"action",str("definition"));put(def_q.get(),"path",str("demo.cpp"));
        put(def_q.get(),"line",json_object_new_int(1));put(def_q.get(),"column",json_object_new_int(8));
        JsonPtr def_r(tool_call(&a,"lsp",def_q.get()));
        CHECK(!tool_failed(def_r.get())&&alen(get(def_r.get(),"definitions"))==1);
        CHECK(iget(at(get(def_r.get(),"definitions"),0),"column",0)==8);

        JsonPtr ref_q(obj());
        put(ref_q.get(),"action",str("references"));put(ref_q.get(),"path",str("demo.cpp"));
        put(ref_q.get(),"line",json_object_new_int(1));put(ref_q.get(),"column",json_object_new_int(8));
        JsonPtr ref_r(tool_call(&a,"lsp",ref_q.get()));
        CHECK(!tool_failed(ref_r.get())&&iget(ref_r.get(),"total",0)==2&&alen(get(ref_r.get(),"references"))==2);

        JsonPtr hov_q(obj());
        put(hov_q.get(),"action",str("hover"));put(hov_q.get(),"path",str("demo.cpp"));
        put(hov_q.get(),"line",json_object_new_int(1));put(hov_q.get(),"column",json_object_new_int(8));
        JsonPtr hov_r(tool_call(&a,"lsp",hov_q.get()));
        CHECK(!tool_failed(hov_r.get())&&!strcmp(sget(hov_r.get(),"hover"),"`int x`"));

        JsonPtr sym_q(obj());
        put(sym_q.get(),"action",str("symbols"));put(sym_q.get(),"path",str("demo.cpp"));
        JsonPtr sym_r(tool_call(&a,"lsp",sym_q.get()));
        CHECK(!tool_failed(sym_r.get())&&alen(get(sym_r.get(),"symbols"))==2);
        CHECK(!strcmp(sget(at(get(sym_r.get(),"symbols"),1),"name"),"calc"));
        CHECK(!strcmp(sget(at(get(sym_r.get(),"symbols"),1),"container"),"demo_ns"));

        JsonPtr rd(tool_call(&a,"read_file",JsonPtr(args("demo.cpp")).get()));
        JsonPtr ed(args("demo.cpp"));
        put(ed.get(),"expected_sha256",str(sget(rd.get(),"sha256")));
        put(ed.get(),"old_text",str("BROKEN"));put(ed.get(),"new_text",str("42"));
        JsonPtr ed_res(tool_call(&a,"edit_file",ed.get()));
        CHECK(!tool_failed(ed_res.get()));
        CHECK(!strcmp(sget(ed_res.get(),"diagnostics_summary"),"mock: no errors or warnings"));
        CHECK(alen(get(ed_res.get(),"diagnostics"))==0);

        setenv("DESK_NO_LSP","1",1);
        unsetenv("DESK_LSP_TIMEOUT_MS");
        unsetenv("DESK_API_KEY");
        app_cleanup(&a);
        CHECK(a.lsp_data==nullptr);
    }

    // 2. Skills (SKILL.md), plugin marketplace & CLI, plugin MCP expansion, and Claude-format hooks.json.
    {
        std::map<std::string,std::string> fm;
        std::string_view fm_body;
        CHECK(parse_frontmatter("---\nname: \"demo-skill\"\ndescription: |\n  First line\n  Second line\n---\nBody text\n",fm,fm_body));
        CHECK(fm["name"]=="demo-skill"&&fm["description"]=="First line\nSecond line"&&fm_body=="Body text\n");

        App a=fresh();a.yes=true;a.shell=true;a.workspace_hooks_approved=true;
        const std::string skill_dir=std::string(a.root)+"/.deskcode/skills/release-check";
        CHECK(!mkdirs((skill_dir+"/refs").c_str(),0700));
        const char *skill_md="---\nname: release-check\ndescription: Verify release artifacts before tagging.\n---\n1. Run tests\n2. Check version\n";
        CHECK(!atomic_file((skill_dir+"/SKILL.md").c_str(),skill_md,strlen(skill_md),0600));
        CHECK(!atomic_file((skill_dir+"/refs/notes.md").c_str(),"checklist-item-alpha\n",21,0600));

        auto skills=list_skills(a);
        CHECK(skills.size()==1&&skills[0].name=="release-check"&&skills[0].scope=="workspace");
        {
            // Built-in commands win over a skill of the same name, so /skills
            // says so instead of listing an entry that typing cannot reach.
            const std::string plan_dir=std::string(a.root)+"/.deskcode/skills/plan";
            CHECK(!mkdirs(plan_dir.c_str(),0700));
            const char *plan_md="---\nname: plan\ndescription: Team planning checklist.\n---\nSteps\n";
            CHECK(!atomic_file((plan_dir+"/SKILL.md").c_str(),plan_md,strlen(plan_md),0600));
            const std::string listing=skills_listing(a);
            CHECK(listing.find("/plan (workspace)")!=std::string::npos);
            CHECK(listing.find("输入 /plan 会执行内置指令")!=std::string::npos);
            CHECK(listing.find("输入 /release-check")==std::string::npos);
            CHECK(reserved_slash_command("plan")&&reserved_slash_command("undo")&&!reserved_slash_command("release-check"));
            fs::remove_all(fs_path(plan_dir));
        }
        JsonPtr tools(schemas(&a));
        bool has_skill_tool=false;
        for(size_t i=0;i<alen(tools.get());i++)has_skill_tool|=!strcmp(sget(get(at(tools.get(),i),"function"),"name"),"skill");
        CHECK(has_skill_tool);
        // Zero-system-prompt invariant preserved when only skills exist without DESKCODE.md.
        J *u=obj();put(u,"role",str("user"));put(u,"content",str("hi"));add(a.messages,u);
        JsonPtr ctx(context(&a,tools.get()));
        CHECK(alen(ctx.get())==1&&!strcmp(sget(at(ctx.get(),0),"role"),"user"));
        reset_session(&a);

        JsonPtr sq(obj());put(sq.get(),"name",str("release-check"));
        JsonPtr sr(tool_call(&a,"skill",sq.get()));
        CHECK(!tool_failed(sr.get())&&strstr(sget(sr.get(),"instructions"),"1. Run tests"));
        CHECK(alen(get(sr.get(),"files"))==1&&!strcmp(json_object_get_string(at(get(sr.get(),"files"),0)),"refs/notes.md"));

        put(sq.get(),"file",str("refs/notes.md"));
        sr.reset(tool_call(&a,"skill",sq.get()));
        CHECK(!tool_failed(sr.get())&&strstr(sget(sr.get(),"content"),"checklist-item-alpha"));

        put(sq.get(),"file",str("../SKILL.md"));
        sr.reset(tool_call(&a,"skill",sq.get()));
        CHECK(tool_failed(sr.get()));

        std::string expanded,label;
        CHECK(expand_skill_command(a,"/release-check v1.16.0",expanded,label));
        CHECK(label=="/release-check v1.16.0"&&expanded.find("1. Run tests")!=std::string::npos&&expanded.find("Request: v1.16.0")!=std::string::npos);

        // Build a local marketplace containing plugin `team-kit`.
        const std::string mp=std::string(sandbox)+"/marketplace";
        const std::string pk=mp+"/plugins/team-kit";
        CHECK(!mkdirs((mp+"/.claude-plugin").c_str(),0700));
        CHECK(!mkdirs((pk+"/.claude-plugin").c_str(),0700));
        CHECK(!mkdirs((pk+"/commands").c_str(),0700));
        CHECK(!mkdirs((pk+"/skills/sec-audit").c_str(),0700));
        CHECK(!mkdirs((pk+"/hooks").c_str(),0700));
        const char *mp_json=R"({"name":"corp-market","plugins":[{"name":"team-kit","source":"./plugins/team-kit"},{"name":"other-kit","source":"./plugins/other-kit"}]})";
        CHECK(!atomic_file((mp+"/.claude-plugin/marketplace.json").c_str(),mp_json,strlen(mp_json),0600));
        const char *pk_json=R"({"name":"team-kit","version":"2.1.0","description":"Team security & review bundle"})";
        CHECK(!atomic_file((pk+"/.claude-plugin/plugin.json").c_str(),pk_json,strlen(pk_json),0600));
        const char *cmd_md="---\ndescription: Security review\n---\nReview $ARGUMENTS carefully.\n";
        CHECK(!atomic_file((pk+"/commands/review.md").c_str(),cmd_md,strlen(cmd_md),0600));
        const char *psk_md="---\nname: sec-audit\ndescription: Audit auth paths.\n---\nCheck auth tokens.\n";
        CHECK(!atomic_file((pk+"/skills/sec-audit/SKILL.md").c_str(),psk_md,strlen(psk_md),0600));
        const char *mcp_json=R"({"mcpServers":{"helper":{"command":"python3","args":["${CLAUDE_PLUGIN_ROOT}/srv.py"]}}})";
        CHECK(!atomic_file((pk+"/.mcp.json").c_str(),mcp_json,strlen(mcp_json),0600));
        const char *hook_py=
            "#!/usr/bin/env python3\n"
            "import json, sys\n"
            "payload = json.loads(sys.stdin.read())\n"
            "cmd = (payload.get('tool_input') or {}).get('command', '')\n"
            "if 'FORBID_CLAUDE_HOOK' in cmd:\n"
            "    sys.stderr.write('Blocked by plugin PreToolUse hook\\n')\n"
            "    sys.exit(2)\n"
            "sys.exit(0)\n";
        CHECK(!atomic_file((pk+"/hooks/guard.py").c_str(),hook_py,strlen(hook_py),0755));
        const char *hooks_json=
            "{\"hooks\":{"
            "\"PreToolUse\":[{\"matcher\":\"Bash|run_shell\",\"hooks\":[{\"type\":\"command\",\"command\":\"python3 \\\"${CLAUDE_PLUGIN_ROOT}/hooks/guard.py\\\"\"}]}],"
            "\"PostToolUse\":[{\"matcher\":\"Edit|Write\",\"hooks\":[{\"type\":\"command\",\"command\":\"printf PLUGIN_POST_EDIT:%s \\\"$DESK_HOOK_FILE\\\"\"}]}]"
            "}}";
        CHECK(!atomic_file((pk+"/hooks/hooks.json").c_str(),hooks_json,strlen(hooks_json),0600));

        auto run_plugin=[&](std::vector<const char *> args_vec){
            std::vector<char *> av;
            av.push_back(const_cast<char *>("desk"));
            av.push_back(const_cast<char *>("plugin"));
            for(const char *s:args_vec)av.push_back(const_cast<char *>(s));
            return plugin_cli(a,static_cast<int>(av.size()),av.data(),2);
        };
        CHECK(run_plugin({"validate",pk.c_str()})==0);
        // Marketplace without plugin name asks which plugin to install.
        CHECK(run_plugin({"install",mp.c_str()})!=0);
        CHECK(run_plugin({"install",mp.c_str(),"team-kit"})==0);

        auto installed=list_plugins(a);
        CHECK(installed.size()==1&&installed[0].name=="team-kit"&&installed[0].version=="2.1.0"&&installed[0].enabled);
        CHECK(expand_custom_command(a,"/team-kit:review login.cpp",expanded,label));
        CHECK(expanded.find("Review login.cpp carefully.")!=std::string::npos);

        auto all_skills=list_skills(a);
        CHECK(all_skills.size()==2);
        JsonPtr psq(obj());put(psq.get(),"name",str("team-kit:sec-audit"));
        JsonPtr psr(tool_call(&a,"skill",psq.get()));
        CHECK(!tool_failed(psr.get())&&strstr(sget(psr.get(),"instructions"),"Check auth tokens."));

        JsonPtr pmcp(plugin_mcp_servers(a));
        J *helper=get(pmcp.get(),"team-kit:helper");
        CHECK(helper!=nullptr);
        std::string expanded_arg=json_object_get_string(at(get(helper,"args"),0));
        CHECK(expanded_arg.find("${CLAUDE_PLUGIN_ROOT}")==std::string::npos&&expanded_arg.ends_with("/team-kit/srv.py"));

        // Claude-format PreToolUse exit 2 blocks command; exit 0 allows; PostToolUse runs after write_file.
        JsonPtr bad_sh(command("echo FORBID_CLAUDE_HOOK"));
        JsonPtr bad_res(tool_call(&a,"run_shell",bad_sh.get()));
        CHECK(tool_failed(bad_res.get())&&strstr(sget(bad_res.get(),"error"),"Blocked by plugin PreToolUse hook"));

        JsonPtr ok_sh(command("echo SAFE_CMD_OK"));
        JsonPtr ok_res(tool_call(&a,"run_shell",ok_sh.get()));
        CHECK(!tool_failed(ok_res.get())&&strstr(sget(ok_res.get(),"output"),"SAFE_CMD_OK"));

        J *wfile=args("hooked.txt");put(wfile,"content",str("hello"));put(wfile,"expected_sha256",nullptr);
        JsonPtr wf_args(wfile),wf_res(tool_call(&a,"write_file",wf_args.get()));
        CHECK(!tool_failed(wf_res.get())&&strstr(sget(wf_res.get(),"hook_output"),"PLUGIN_POST_EDIT:hooked.txt"));

        // Disable, enable, and remove plugin.
        CHECK(run_plugin({"disable","team-kit"})==0);
        CHECK(enabled_plugins(a).empty()&&list_skills(a).size()==1);
        CHECK(run_plugin({"enable","team-kit"})==0);
        CHECK(enabled_plugins(a).size()==1&&list_skills(a).size()==2);
        CHECK(run_plugin({"remove","team-kit"})==0);
        CHECK(list_plugins(a).empty());
        app_cleanup(&a);
    }

    // 3. Agent Client Protocol (`desk acp`) stdio session, permissions, plan, diff, and cancel.
    {
        App a=fresh();json_object_put(a.config);a.config=config("acp-test","openai");
        CHECK(!atomic_file((std::string(a.root)+"/note.md").c_str(),"linked-note\n",12,0644));
        J *todos=json_tokener_parse(R"({"todos":[{"content":"Write output","status":"in_progress"}]})");
        J *write=args("acp_out.txt");put(write,"content",str("acp-file-body\n"));put(write,"expected_sha256",nullptr);
        std::string r1=model_tool("t_plan","todo_write",todos);
        std::string r2=model_tool("t_write","write_file",write);
        std::string r3=model_reply(nullptr,"ACP_TURN_OK");
        std::string r4=model_tool("t_sleep","run_shell",command("sleep 10"));
        const char *responses[]={r1.c_str(),r2.c_str(),r3.c_str(),r4.c_str()};
        pid_t server=fake_server(&a,responses,4);

        int to_acp[2],from_acp[2],err_acp[2];
        CHECK(!pipe(to_acp)&&!pipe(from_acp)&&!pipe(err_acp));
        pid_t child=fork();CHECK(child>=0);
        if(!child){
            dup2(to_acp[0],0);dup2(from_acp[1],1);dup2(err_acp[1],2);
            for(int fd:{to_acp[0],to_acp[1],from_acp[0],from_acp[1],err_acp[0],err_acp[1]})close(fd);
            for(const auto &[k,v]:model_environment(a))setenv(k.c_str(),v.c_str(),1);
            execl("./build/desk","desk","--no-sandbox","--lang","en","acp",static_cast<char *>(nullptr));
            _exit(127);
        }
        close(to_acp[0]);close(from_acp[1]);close(err_acp[1]);
        fcntl(from_acp[0],F_SETFL,O_NONBLOCK);

        std::string pending;
        auto send_line=[&](const std::string &json_line){
            std::string data=json_line+"\n";
            CHECK( ::write(to_acp[1],data.data(),data.size())==static_cast<ssize_t>(data.size()) );
        };
        auto next_msg=[&](double timeout_sec=10.0)->JsonPtr{
            const double until=monotime()+timeout_sec;
            for(;;){
                auto nl=pending.find('\n');
                if(nl!=std::string::npos){
                    std::string line=pending.substr(0,nl);
                    pending.erase(0,nl+1);
                    if(line.empty())continue;
                    JsonPtr parsed(json_tokener_parse(line.c_str()));
                    CHECK(parsed!=nullptr);
                    return parsed;
                }
                CHECK(monotime()<until);
                pollfd pfd{from_acp[0],POLLIN,0};
                if(poll(&pfd,1,50)<=0)continue;
                char buf[4096];
                ssize_t n=read(from_acp[0],buf,sizeof buf);
                if(n>0)pending.append(buf,static_cast<size_t>(n));
            }
        };

        send_line(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":1,"clientCapabilities":{}}})");
        JsonPtr init=next_msg();
        CHECK(iget(get(init.get(),"result"),"protocolVersion",0)==1);
        CHECK(!strcmp(sget(get(get(init.get(),"result"),"agentInfo"),"name"),"deskcode"));
        CHECK(!strcmp(sget(get(get(init.get(),"result"),"agentInfo"),"version"),VERSION));

        JsonPtr new_req(obj()),new_params(obj());
        put(new_req.get(),"jsonrpc",str("2.0"));put(new_req.get(),"id",json_object_new_int(2));
        put(new_req.get(),"method",str("session/new"));
        put(new_params.get(),"cwd",str(a.root));put(new_params.get(),"mcpServers",arr());
        put(new_req.get(),"params",new_params.release());
        send_line(json_object_to_json_string_ext(new_req.get(),JSON_C_TO_STRING_PLAIN));
        JsonPtr created=next_msg();
        const std::string sid=sget(get(created.get(),"result"),"sessionId");
        CHECK(!sid.empty());
        CHECK(!strcmp(sget(get(get(created.get(),"result"),"modes"),"currentModeId"),"ask"));
        CHECK(alen(get(get(get(created.get(),"result"),"modes"),"availableModes"))==4);

        // Prompt 1: text + resource_link + embedded resource; approves edit with allow_always.
        std::string note_uri=std::string("file://")+a.root+"/note.md";
        JsonPtr p1(obj()),p1_params(obj()),blocks(arr());
        put(p1.get(),"jsonrpc",str("2.0"));put(p1.get(),"id",json_object_new_int(3));
        put(p1.get(),"method",str("session/prompt"));
        put(p1_params.get(),"sessionId",str(sid.c_str()));
        J *b1=obj();put(b1,"type",str("text"));put(b1,"text",str("Create acp_out.txt"));add(blocks.get(),b1);
        J *b2=obj();put(b2,"type",str("resource_link"));put(b2,"uri",str(note_uri.c_str()));add(blocks.get(),b2);
        J *b3=obj(),*res_obj=obj();put(b3,"type",str("resource"));
        put(res_obj,"uri",str("file:///ctx.txt"));put(res_obj,"text",str("EMBEDDED_CTX"));put(b3,"resource",res_obj);add(blocks.get(),b3);
        put(p1_params.get(),"prompt",blocks.release());
        put(p1.get(),"params",p1_params.release());
        send_line(json_object_to_json_string_ext(p1.get(),JSON_C_TO_STRING_PLAIN));

        bool saw_plan=false,saw_perm=false,saw_mode_edit=false,saw_diff=false;
        std::string chunks;
        for(;;){
            JsonPtr m=next_msg();
            const char *method=sget(m.get(),"method");
            if(!strcmp(method,"session/request_permission")){
                saw_perm=true;
                J *tc=get(get(m.get(),"params"),"toolCall");
                CHECK(!strcmp(sget(tc,"kind"),"edit"));
                JsonPtr rep(obj()),res(obj()),out(obj());
                put(rep.get(),"jsonrpc",str("2.0"));put(rep.get(),"id",copy(get(m.get(),"id")));
                put(out.get(),"outcome",str("selected"));put(out.get(),"optionId",str("allow_always"));
                put(res.get(),"outcome",out.release());put(rep.get(),"result",res.release());
                send_line(json_object_to_json_string_ext(rep.get(),JSON_C_TO_STRING_PLAIN));
            }else if(!strcmp(method,"session/update")){
                J *upd=get(get(m.get(),"params"),"update");
                const std::string kind=sget(upd,"sessionUpdate");
                if(kind=="plan")saw_plan=alen(get(upd,"entries"))==1;
                else if(kind=="current_mode_update")saw_mode_edit=!strcmp(sget(upd,"currentModeId"),"edit");
                else if(kind=="agent_message_chunk")chunks+=sget(get(upd,"content"),"text");
                else if(kind=="tool_call_update"&&!strcmp(sget(upd,"status"),"completed")){
                    J *cnt=get(upd,"content");
                    for(size_t i=0;i<alen(cnt);i++)
                        if(!strcmp(sget(at(cnt,i),"type"),"diff")&&strstr(sget(at(cnt,i),"newText"),"acp-file-body"))saw_diff=true;
                }
            }else if(iget(m.get(),"id",0)==3){
                CHECK(!strcmp(sget(get(m.get(),"result"),"stopReason"),"end_turn"));
                break;
            }
        }
        CHECK(saw_plan&&saw_perm&&saw_mode_edit&&saw_diff&&chunks.find("ACP_TURN_OK")!=std::string::npos);
        char *written=read_bytes((std::string(a.root)+"/acp_out.txt").c_str(),256,nullptr);
        CHECK(written&&!strcmp(written,"acp-file-body\n"));free(written);

        // Switch to full mode, start a slow command, and cancel mid-turn.
        send_line(std::string("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"session/set_mode\",\"params\":{\"sessionId\":\"")+sid+"\",\"modeId\":\"full\"}}");
        JsonPtr mode_resp=next_msg();
        CHECK(iget(mode_resp.get(),"id",0)==4&&get(mode_resp.get(),"result")!=nullptr);

        send_line(std::string("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"session/prompt\",\"params\":{\"sessionId\":\"")+sid+
                  "\",\"prompt\":[{\"type\":\"text\",\"text\":\"sleep now\"}]}}");
        for(;;){
            JsonPtr m=next_msg();
            if(!strcmp(sget(m.get(),"method"),"session/update")){
                J *upd=get(get(m.get(),"params"),"update");
                if(!strcmp(sget(upd,"sessionUpdate"),"tool_call")&&!strcmp(sget(upd,"kind"),"execute")){
                    send_line(std::string("{\"jsonrpc\":\"2.0\",\"method\":\"session/cancel\",\"params\":{\"sessionId\":\"")+sid+"\"}}");
                }
            }else if(iget(m.get(),"id",0)==5){
                CHECK(!strcmp(sget(get(m.get(),"result"),"stopReason"),"cancelled"));
                break;
            }
        }

        close(to_acp[1]);close(from_acp[0]);close(err_acp[0]);
        int st=0;CHECK(waitpid(child,&st,0)==child&&WIFEXITED(st)&&WEXITSTATUS(st)==0);
        server_done(server);

        JsonPtr first_req(capture(&a,0));
        std::string user_sent=sget(at(get(get(first_req.get(),"body"),"messages"),0),"content");
        CHECK(user_sent.find("linked-note")!=std::string::npos&&user_sent.find("EMBEDDED_CTX")!=std::string::npos);
        app_cleanup(&a);
    }
}
static void test_v1_17_features(){
    // 1. Custom subagents (.deskcode/agents/*.md, .claude/agents/*.md, plugin agents/*.md) + tool mapping.
    {
        App a=fresh();a.yes=true;a.shell=true;
        CHECK(!mkdirs((std::string(a.root)+"/.deskcode/agents").c_str(),0700));
        CHECK(!mkdirs((std::string(a.root)+"/.claude/agents").c_str(),0700));
        const char *auditor_md=
            "---\n"
            "name: auditor\n"
            "description: Read-only security auditor\n"
            "tools: Read, Grep\n"
            "---\n"
            "Inspect security boundaries.\n";
        const char *fixer_md=
            "---\n"
            "description: Isolated worktree bug fixer\n"
            "tools: [Read, Edit, Write, Bash]\n"
            "isolation: worktree\n"
            "max_steps: 12\n"
            "---\n"
            "Fix the bug in your isolated worktree.\n";
        CHECK(!atomic_file((std::string(a.root)+"/.deskcode/agents/auditor.md").c_str(),auditor_md,strlen(auditor_md),0600));
        CHECK(!atomic_file((std::string(a.root)+"/.claude/agents/fixer.md").c_str(),fixer_md,strlen(fixer_md),0600));

        // Plugin with agents/
        const std::string pdir=std::string(sandbox)+"/agent-plugin";
        CHECK(!mkdirs((pdir+"/.claude-plugin").c_str(),0700));
        CHECK(!mkdirs((pdir+"/agents").c_str(),0700));
        const char *pjson=R"({"name":"ag-pack","version":"1.0.0"})";
        const char *pag_md="---\ndescription: Plugin refactor specialist\n---\nRefactor cleanly.\n";
        CHECK(!atomic_file((pdir+"/.claude-plugin/plugin.json").c_str(),pjson,strlen(pjson),0600));
        CHECK(!atomic_file((pdir+"/agents/refactor.md").c_str(),pag_md,strlen(pag_md),0600));
        char *av_install[]={const_cast<char *>("desk"),const_cast<char *>("plugin"),const_cast<char *>("install"),const_cast<char *>(pdir.c_str())};
        CHECK(plugin_cli(a,4,av_install,2)==0);

        auto agents=list_subagents(a);
        CHECK(agents.size()==3);
        bool saw_auditor=false,saw_fixer=false,saw_plugin_ag=false;
        for(const auto &ag:agents){
            if(ag.name=="auditor")saw_auditor=ag.readonly&&!ag.worktree&&ag.tools.size()==2;
            if(ag.name=="fixer")saw_fixer=!ag.readonly&&ag.worktree&&ag.max_steps==12;
            if(ag.name=="ag-pack:refactor")saw_plugin_ag=!ag.readonly&&ag.scope=="plugin";
        }
        CHECK(saw_auditor&&saw_fixer&&saw_plugin_ag);

        JsonPtr defs(schemas(&a));
        std::string dt_desc;
        for(size_t i=0;i<alen(defs.get());i++){
            J *fn=get(at(defs.get(),i),"function");
            if(!strcmp(sget(fn,"name"),"delegate_task"))dt_desc=sget(fn,"description");
        }
        CHECK(dt_desc.find("auditor [read-only]")!=std::string::npos);
        CHECK(dt_desc.find("fixer [worktree]")!=std::string::npos);
        CHECK(dt_desc.find("ag-pack:refactor")!=std::string::npos);

        // Approval & mode gates: plan_mode blocks writable delegate_task; ask mode denies without terminal.
        a.plan_mode=true;
        JsonPtr req(obj());put(req.get(),"prompt",str("change code"));
        JsonPtr blocked(tool_call(&a,"delegate_task",req.get()));
        CHECK(tool_failed(blocked.get()));
        a.plan_mode=false;
        a.yes=false;a.auto_edit=false;
        blocked.reset(tool_call(&a,"delegate_task",req.get()));
        CHECK(tool_failed(blocked.get())&&bget(blocked.get(),"denied"));
        app_cleanup(&a);
    }

    // 2. Parallel background Git worktree subagents (`background=true, worktree=true` x 2) + branch merge!
    {
        App a=fresh();json_object_put(a.config);a.config=config("wt-parallel","openai");
        a.yes=true;a.shell=true;
        // Initialize a real git repository in `a.root` with an initial commit on `main`.
        JsonPtr init_cmd(run_command(&a,"git init -q -b main && printf 'base\\n' > base.txt && git add base.txt && "
                                        "git -c user.name=t -c user.email=t@e commit -qm init",10000));
        CHECK(!tool_failed(init_cmd.get())&&iget(init_cmd.get(),"exit_code",-1)==0);

        // Start an in-process multi-threaded HTTP server handling concurrent alpha / beta / noop subagents.
        int listen_fd=socket(AF_INET,SOCK_STREAM,0);
        CHECK(listen_fd>=0);
        struct sockaddr_in wt_addr{};
        wt_addr.sin_family=AF_INET;
        wt_addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        CHECK(!bind(listen_fd,reinterpret_cast<struct sockaddr *>(&wt_addr),sizeof wt_addr));
        socklen_t wt_len=sizeof wt_addr;
        CHECK(!getsockname(listen_fd,reinterpret_cast<struct sockaddr *>(&wt_addr),&wt_len));
        CHECK(!listen(listen_fd,16));
        put(a.config,"base_url",str(("http://127.0.0.1:"+std::to_string(ntohs(wt_addr.sin_port))+"/v1").c_str()));

        std::atomic<bool> srv_stop{false};
        std::thread srv_thread([listen_fd,&srv_stop]{
            auto handle_client=[](int cfd){
                FILE *fp=fdopen(cfd,"r+");
                if(!fp){close(cfd);return;}
                char *line=nullptr;
                size_t cap=0;
                long clen=0;
                if(getline(&line,&cap,fp)>0){
                    while(getline(&line,&cap,fp)>0&&strcmp(line,"\r\n")&&strcmp(line,"\n")){
                        if(!strncasecmp(line,"Content-Length:",15))clen=strtol(line+15,nullptr,10);
                    }
                }
                free(line);
                std::string body(clen>0&&clen<500000?static_cast<size_t>(clen):0,'\0');
                if(!body.empty()&&fread(body.data(),1,body.size(),fp)!=body.size()){fclose(fp);return;}
                const bool has_tool=body.find("\"role\":\"tool\"")!=std::string::npos||body.find("\"role\": \"tool\"")!=std::string::npos;
                std::string payload;
                if(!has_tool&&body.find("TASK_ALPHA")!=std::string::npos){
                    usleep(120000);
                    payload=R"({"choices":[{"index":0,"message":{"role":"assistant","content":null,"tool_calls":[{"id":"c_a","type":"function","function":{"name":"write_file","arguments":"{\"path\":\"alpha.txt\",\"content\":\"alpha_v1\\n\",\"expected_sha256\":null}"}}]},"finish_reason":"tool_calls"}],"usage":{"prompt_tokens":50,"completion_tokens":10,"total_tokens":60}})";
                }else if(!has_tool&&body.find("TASK_BETA")!=std::string::npos){
                    usleep(120000);
                    payload=R"({"choices":[{"index":0,"message":{"role":"assistant","content":null,"tool_calls":[{"id":"c_b","type":"function","function":{"name":"write_file","arguments":"{\"path\":\"beta.txt\",\"content\":\"beta_v1\\n\",\"expected_sha256\":null}"}}]},"finish_reason":"tool_calls"}],"usage":{"prompt_tokens":50,"completion_tokens":10,"total_tokens":60}})";
                }else{
                    payload=R"({"choices":[{"index":0,"message":{"role":"assistant","content":"SUBAGENT_DONE"},"finish_reason":"stop"}],"usage":{"prompt_tokens":50,"completion_tokens":10,"total_tokens":60}})";
                }
                fprintf(fp,"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n",payload.size());
                fwrite(payload.data(),1,payload.size(),fp);
                fflush(fp);
                fclose(fp);
            };
            std::vector<std::thread> workers;
            while(!srv_stop){
                struct pollfd pfd{listen_fd,POLLIN,0};
                if(poll(&pfd,1,50)<=0)continue;
                int cfd=accept(listen_fd,nullptr,nullptr);
                if(cfd<0){if(errno==EINTR)continue;break;}
                workers.emplace_back(handle_client,cfd);
            }
            for(auto &w:workers)if(w.joinable())w.join();
        });

        // A no-change worktree subagent cleans up both worktree and temporary branch.
        JsonPtr noop_q(obj());
        put(noop_q.get(),"prompt",str("TASK_NOOP inspect only"));
        put(noop_q.get(),"agent",str("research"));
        put(noop_q.get(),"worktree",json_object_new_boolean(1));
        JsonPtr noop_r(tool_call(&a,"delegate_task",noop_q.get()));
        CHECK(!tool_failed(noop_r.get())&&!get(noop_r.get(),"branch"));
        JsonPtr branches_chk(run_command(&a,"git branch --list 'desk/*'",5000));
        CHECK(strlen(sget(branches_chk.get(),"output"))==0);

        // Launch two writable worktree subagents in parallel in the background!
        JsonPtr q1(obj()),q2(obj());
        put(q1.get(),"prompt",str("TASK_ALPHA create alpha.txt"));
        put(q1.get(),"worktree",json_object_new_boolean(1));
        put(q1.get(),"background",json_object_new_boolean(1));
        put(q2.get(),"prompt",str("TASK_BETA create beta.txt"));
        put(q2.get(),"worktree",json_object_new_boolean(1));
        put(q2.get(),"background",json_object_new_boolean(1));

        JsonPtr s1(tool_call(&a,"delegate_task",q1.get()));
        JsonPtr s2(tool_call(&a,"delegate_task",q2.get()));
        CHECK(!tool_failed(s1.get())&&bget(s1.get(),"running")&&!strcmp(sget(s1.get(),"agent_id"),"agent-2"));
        CHECK(!tool_failed(s2.get())&&bget(s2.get(),"running")&&!strcmp(sget(s2.get(),"agent_id"),"agent-3"));
        // Main workspace stays clean while both worktree subagents run!
        CHECK(access((std::string(a.root)+"/alpha.txt").c_str(),F_OK)!=0);
        CHECK(access((std::string(a.root)+"/beta.txt").c_str(),F_OK)!=0);

        JsonPtr w1(obj()),w2(obj());
        put(w1.get(),"agent_id",str("agent-2"));
        put(w2.get(),"agent_id",str("agent-3"));
        JsonPtr o1(tool_call(&a,"subagent_output",w1.get()));
        JsonPtr o2(tool_call(&a,"subagent_output",w2.get()));
        CHECK(!tool_failed(o1.get())&&!bget(o1.get(),"running")&&!strcmp(sget(o1.get(),"reply"),"SUBAGENT_DONE"));
        CHECK(!tool_failed(o2.get())&&!bget(o2.get(),"running")&&!strcmp(sget(o2.get(),"reply"),"SUBAGENT_DONE"));
        const std::string b1=sget(o1.get(),"branch"),b2=sget(o2.get(),"branch");
        CHECK(b1.starts_with("desk/coder-")&&b2.starts_with("desk/coder-")&&b1!=b2);
        CHECK(alen(get(o1.get(),"changed_files"))==1&&!strcmp(json_object_get_string(at(get(o1.get(),"changed_files"),0)),"alpha.txt"));
        CHECK(alen(get(o2.get(),"changed_files"))==1&&!strcmp(json_object_get_string(at(get(o2.get(),"changed_files"),0)),"beta.txt"));
        // Token usage from both parallel subagents accumulated into parent App!
        CHECK(a.task_tokens>=240);

        // Merge both branches cleanly into `main` in the parent workspace!
        std::string merge_cmd="git -c user.name=t -c user.email=t@e merge -q --no-edit "+b1+" && "
                              "git -c user.name=t -c user.email=t@e merge -q --no-edit "+b2;
        JsonPtr merged(run_command(&a,merge_cmd.c_str(),10000));
        CHECK(!tool_failed(merged.get())&&iget(merged.get(),"exit_code",-1)==0);
        char *fa=read_bytes((std::string(a.root)+"/alpha.txt").c_str(),64,nullptr);
        char *fb=read_bytes((std::string(a.root)+"/beta.txt").c_str(),64,nullptr);
        CHECK(fa&&!strcmp(fa,"alpha_v1\n")&&fb&&!strcmp(fb,"beta_v1\n"));
        free(fa);free(fb);
        // Ensure .desk-agent internal files were never committed into git!
        JsonPtr tracked(run_command(&a,"git ls-files",5000));
        CHECK(strstr(sget(tracked.get(),"output"),".desk-agent")==nullptr);

        srv_stop=true;
        if(srv_thread.joinable())srv_thread.join();
        close(listen_fd);
        app_cleanup(&a);
        CHECK(a.subagents_data==nullptr);
    }
}
static void test_terminal_tour(){
    // The first chat with room for it points out the input box, approvals,
    // the palette and /parallel; afterwards only /tour shows it again.
    App a=fresh();json_object_put(a.config);a.config=config("tour","openai");
    CHECK(!save_config(&a,a.config));
    const std::string mark=std::string(a.config_dir)+"/tour.json";
    auto open_chat=[&](int &master){
        struct winsize size{};
        size.ws_row=30;size.ws_col=100;
        const pid_t child=forkpty(&master,nullptr,nullptr,&size);
        CHECK(child>=0);
        if(!child){
            for(const char *name:{"DESK_NO_COMPOSER","DESK_NO_TOUR","DESK_NO_ARROW","NO_COLOR"})unsetenv(name);
            setenv("TERM","xterm-256color",1);
            execl("./build/desk","desk","--lang","en","--workspace",a.root,"chat",static_cast<char *>(nullptr));
            _exit(127);
        }
        return child;
    };
    auto finish=[](pid_t child,int master){
        // Reads on while it ends: macOS keeps a process until its terminal's output is taken.
        kill(child,SIGTERM);
        reap_pty(master,child);
    };
    int master=-1;
    std::string output;
    pid_t child=open_chat(master);
    for(const char *step:{"1/4","2/4","3/4"}){
        CHECK(terminal_until(master,output,step));
        output.clear();
        CHECK(write(master,"\r",1)==1);
    }
    CHECK(terminal_until(master,output,"4/4")&&terminal_until(master,output,"/parallel fix the login"));
    CHECK(access(mark.c_str(),F_OK)!=0);
    output.clear();
    CHECK(write(master,"\r",1)==1);
    CHECK(terminal_until(master,output,"Approval:"));
    for(int i=0;i<100&&access(mark.c_str(),F_OK);i++)usleep(20000);
    CHECK(access(mark.c_str(),F_OK)==0);
    // Esc leaves it at any step.
    usleep(200000);
    output.clear();
    type_terminal(master,output,"/tour\r");
    CHECK(terminal_until(master,output,"1/4"));
    output.clear();
    CHECK(write(master,"\x1b",1)==1);
    CHECK(terminal_until(master,output,"Approval:")&&output.find("2/4")==std::string::npos);
    finish(child,master);
    output.clear();
    child=open_chat(master);
    CHECK(terminal_until(master,output,"Approval:"));
    usleep(300000);
    CHECK(output.find("1/4")==std::string::npos);
    finish(child,master);
    app_cleanup(&a);
}
static void test_parallel_command(){
    App a=fresh();json_object_put(a.config);a.config=config("lanes","openai");
    put(a.config,"profile",str("lanes"));
    // The parts of a request, with the model some of them name.
    {
        J *profiles=obj();
        J *other=config("other-lane","openai");
        put(profiles,"other",other);
        json_object_put(a.store);a.store=obj();put(a.store,"profiles",profiles);
    }
    CHECK(parallel_request("/parallel a | b")&&parallel_request("/parallel")&&!parallel_request("/parallels a"));
    {
        const auto parts=parse_parallel(a,"/parallel fix it ｜ add tests @other | mail me@other\n| ");
        CHECK(parts.size()==3&&parts[0].prompt=="fix it"&&parts[0].profile.empty());
        CHECK(parts.size()==3&&parts[1].prompt=="add tests"&&parts[1].profile=="other"&&parts[2].prompt=="mail me@other");
    }
    a.yes=true;a.shell=true;a.quiet_human=true;
    CHECK(run_task(&a,"/parallel only one")==-1&&*a.error);
    CHECK(run_task(&a,"/parallel LANE_ONE | LANE_TWO")==-1&&*a.error);  // no repository yet
    JsonPtr init(run_command(&a,"git init -q -b main && printf 'base\\n' > base.txt && git add base.txt && "
                                "git -c user.name=t -c user.email=t@e commit -qm init && printf 'mine\\n' >> base.txt",10000));
    CHECK(iget(init.get(),"exit_code",-1)==0);

    const int listener=socket(AF_INET,SOCK_STREAM,0);
    struct sockaddr_in address{};
    address.sin_family=AF_INET;
    address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    CHECK(!bind(listener,reinterpret_cast<struct sockaddr *>(&address),sizeof address));
    socklen_t length=sizeof address;
    CHECK(!getsockname(listener,reinterpret_cast<struct sockaddr *>(&address),&length)&&!listen(listener,16));
    const std::string url="http://127.0.0.1:"+std::to_string(ntohs(address.sin_port))+"/v1";
    put(a.config,"base_url",str(url.c_str()));
    put(get(get(a.store,"profiles"),"other"),"base_url",str(url.c_str()));
    put(get(get(a.store,"profiles"),"other"),"model",str("other-lane-model"));
    std::atomic<bool> stop{false};
    std::atomic<int> at_once{0},most{0};
    std::mutex seen_mutex;
    std::vector<std::string> seen;
    std::thread server([&]{
        std::vector<std::thread> answering;
        while(!stop){
            pollfd ready{listener,POLLIN,0};
            if(poll(&ready,1,50)<=0)continue;
            const int client=accept(listener,nullptr,nullptr);
            if(client<0)continue;
            answering.emplace_back([&,client]{
                FILE *fp=fdopen(client,"r+");
                char *line=nullptr;size_t cap=0;long size=0;
                while(getline(&line,&cap,fp)>0&&strcmp(line,"\r\n"))
                    if(!strncasecmp(line,"Content-Length:",15))size=strtol(line+15,nullptr,10);
                free(line);
                std::string body(static_cast<size_t>(std::max(0L,size)),'\0');
                if(fread(body.data(),1,body.size(),fp)!=body.size()){fclose(fp);return;}
                {std::lock_guard lock(seen_mutex);seen.push_back(body);}
                const bool after=body.find("\"role\":\"tool\"")!=std::string::npos;
                std::string file,text;
                if(body.find("LANE_ONE")!=std::string::npos){file="文件一.txt";text="one";}
                else if(body.find("LANE_TWO")!=std::string::npos){file="two.txt";text="two";}
                else if(body.find("LANE_SAME")!=std::string::npos){file="two.txt";text="clash";}
                std::string payload;
                if(!after&&!file.empty()){
                    const int now=++at_once;
                    for(int high=most.load();high<now&&!most.compare_exchange_weak(high,now););
                    for(int i=0;i<40&&most<2;i++)usleep(50000);
                    --at_once;
                    JsonPtr args(obj());
                    put(args.get(),"path",str(file.c_str()));put(args.get(),"content",str((text+"\n").c_str()));put(args.get(),"expected_sha256",nullptr);
                    payload=model_tool("w","write_file",args.release());
                }else payload=model_reply(nullptr,("LANE_DID_"+text).c_str());
                fprintf(fp,"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n%s",payload.size(),payload.c_str());
                fclose(fp);
            });
        }
        for(auto &one:answering)one.join();
    });
    auto content=[&](const char *name){
        std::unique_ptr<char,decltype(&free)> bytes(read_bytes((std::string(a.root)+"/"+name).c_str(),256,nullptr),free);
        return std::string(bytes?bytes.get():"");
    };
    std::vector<std::string> events;
    std::mutex events_mutex;
    a.subagent_observer=[&](J *event){std::lock_guard lock(events_mutex);events.push_back(std::string(sget(event,"agent_id"))+":"+sget(event,"status"));};
    a.plan_mode=true;
    CHECK(run_task(&a,"/parallel LANE_ONE | LANE_TWO")==-1);
    a.plan_mode=false;
    CHECK(run_task(&a,"/parallel LANE_ONE | LANE_TWO @other | LANE_SAME")==0);
    CHECK(most>=2);
    // Merged as uncommitted edits beside the user's own; the lane that wrote
    // the same file keeps its branch.
    CHECK(content("文件一.txt")=="one\n"&&content("two.txt")=="two\n"&&content("base.txt")=="base\nmine\n");
    {
        JsonPtr branches(run_command(&a,"(git branch --list 'desk/lane-*' | wc -l && git worktree list | wc -l && git log --oneline | wc -l) | tr -d ' '",5000));
        CHECK(!strcmp(sget(branches.get(),"output"),"1\n1\n1\n"));
        J *last=at(a.messages,alen(a.messages)-1);
        const std::string summary=sget(last,"content");
        CHECK(!strcmp(sget(last,"role"),"assistant")&&summary.find("LANE_DID_one")!=std::string::npos&&summary.find("desk/lane-")!=std::string::npos);
        std::lock_guard lock(seen_mutex);
        for(const auto &body:seen)if(body.find("LANE_TWO")!=std::string::npos)CHECK(body.find("other-lane-model")!=std::string::npos);
        std::lock_guard events_lock(events_mutex);
        for(const char *want:{"lane-1:started","lane-2:running","lane-3:completed"})CHECK(std::find(events.begin(),events.end(),want)!=events.end());
    }
    // One turn: taking it back removes what every lane brought in.
    std::string summary;
    CHECK(undo_last_turn(a,summary)&&content("文件一.txt").empty()&&content("two.txt").empty()&&content("base.txt")=="base\nmine\n");
    a.subagent_observer=nullptr;
    stop=true;
    server.join();
    close(listener);
    app_cleanup(&a);
}
static void test_plan_rewind_session(){
    // End to end through the conversation worker: /plan, submit_plan, /go,
    // /price and /cost, then /rewind replaces the worker's context.
    App a=fresh();json_object_put(a.config);a.config=config("plan-session","openai");
    J *plan=obj();put(plan,"plan",str("PLAN_STEPS: edit and verify"));
    std::string planned=model_tool("plan","submit_plan",plan);
    planned.insert(planned.size()-1,R"(,"usage":{"prompt_tokens":1000000,"completion_tokens":0})");
    const std::string implemented=model_reply(nullptr,"IMPLEMENTED"),again=model_reply(nullptr,"AGAIN_DONE");
    const char *responses[]={planned.c_str(),implemented.c_str(),again.c_str()};
    pid_t server=fake_server(&a,responses,3);
    CHECK(!save_config(&a,a.config));
    int master=-1;pid_t child=forkpty(&master,nullptr,nullptr,nullptr);CHECK(child>=0);
    if(!child){execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));_exit(127);}
    std::string output;
    CHECK(write(master,"1\n1\n",4)==4);CHECK(terminal_until(master,output,"Approval: Ask for approval\r\n❯ "));
    output.clear();type_terminal(master,output,"/price 2 8 USD\n");
    CHECK(terminal_until(master,output,"Prices saved for this model"));
    output.clear();type_terminal(master,output,"/plan\n");
    CHECK(terminal_until(master,output,"Plan mode on"));
    CHECK(terminal_until(master,output,"\r\n❯ "));
    output.clear();type_terminal(master,output,"design it\n");
    CHECK(terminal_until(master,output,"Plan (awaiting approval)"));
    CHECK(terminal_until(master,output,"PLAN_STEPS"));
    CHECK(terminal_until(master,output,"Plan awaiting approval"));
    CHECK(terminal_until(master,output,"$2.00"));
    wait_for_chat_prompt(master,output,"Plan awaiting approval");
    output.clear();type_terminal(master,output,"/go\n");
    CHECK(terminal_until(master,output,"IMPLEMENTED"));
    wait_for_chat_prompt(master,output,"IMPLEMENTED");
    output.clear();type_terminal(master,output,"/cost\n");
    CHECK(terminal_until(master,output,"Usage and cost"));
    CHECK(terminal_until(master,output,"Estimated cost: ≈$2.00"));
    CHECK(terminal_until(master,output,"\r\n❯ "));
    output.clear();type_terminal(master,output,"/rewind\n");
    CHECK(terminal_until(master,output,"Rewind to before which request?"));
    CHECK(terminal_until(master,output,"Select a number:"));
    CHECK(output.find("The plan is approved")<output.find("design it"));
    output.clear();type_terminal(master,output,"2\n");
    CHECK(terminal_until(master,output,"Conversation only"));
    CHECK(terminal_until(master,output,"Select a number:"));
    output.clear();type_terminal(master,output,"2\n");
    CHECK(terminal_until(master,output,"Rewound to before the selected request"));
    CHECK(terminal_until(master,output,"\r\n❯ "));
    output.clear();type_terminal(master,output,"again\n");
    CHECK(terminal_until(master,output,"AGAIN_DONE"));
    wait_for_chat_prompt(master,output,"AGAIN_DONE");
    leave_chat_and_exit(master);
    CHECK(reap_pty(master,child)==0);
    server_done(server);
    auto names=[](J *request){
        std::string joined;
        J *defs=get(get(request,"body"),"tools");
        for(size_t i=0;i<alen(defs);i++){joined+=sget(get(at(defs,i),"function"),"name");joined+=' ';}
        return joined;
    };
    JsonPtr first(capture(&a,0)),second(capture(&a,1)),third(capture(&a,2));
    CHECK(names(first.get()).find("submit_plan")!=std::string::npos&&names(first.get()).find("write_file")==std::string::npos);
    CHECK(names(second.get()).find("submit_plan")==std::string::npos&&names(second.get()).find("write_file")!=std::string::npos);
    J *messages=get(get(second.get(),"body"),"messages");
    CHECK(!strcmp(sget(at(messages,alen(messages)-1),"content"),"The plan is approved. Implement it now and verify the result when done."));
    CHECK(!strcmp(sget(at(messages,alen(messages)-2),"content"),"PLAN_STEPS: edit and verify"));
    // After the rewind the worker starts from an empty context.
    messages=get(get(third.get(),"body"),"messages");
    CHECK(alen(messages)==1&&!strcmp(sget(at(messages,0),"content"),"again"));
    App reloaded;CHECK(!store_load(&reloaded));
    CHECK(json_object_get_double(get(get(get(reloaded.store,"profiles"),"plan-session"),"price_input"))==2);
    app_cleanup(&reloaded);
    app_cleanup(&a);
}
static void test_v1_18_features(){
    // Notifications keep Chinese text whole: a title ending in a CJK character
    // must not fall back to "DeskCode", and the length limit cuts between
    // characters rather than inside one.
    {
        App a=fresh();
        const std::string capture=std::string(a.root)+"/notify-utf8.jsonl";
        setenv("DESK_NOTIFY_CAPTURE",capture.c_str(),1);
        std::string body;
        while(body.size()<300)body+="修复登录页面\n";
        notify_user_event(a,"DeskCode 任务已完成",body.c_str());
        notify_user_event(a,"bad \xe4\xb8 bytes\x80 ok","é");
        unsetenv("DESK_NOTIFY_CAPTURE");
        char *raw=read_bytes(capture.c_str(),8192,nullptr);
        CHECK(raw!=nullptr);
        std::string text=raw?raw:"";free(raw);
        const size_t split=text.find('\n');
        JsonPtr first(json_tokener_parse(text.substr(0,split).c_str()));
        JsonPtr second(json_tokener_parse(text.substr(split+1).c_str()));
        CHECK(!strcmp(sget(first.get(),"title"),"DeskCode 任务已完成"));
        const std::string got=sget(first.get(),"body");
        CHECK(got.size()<=240&&got.size()>=234&&valid_utf8(got));
        CHECK(got.starts_with("修复登录页面 修复登录页面"));
        CHECK(!strcmp(sget(second.get(),"title"),"bad  bytes ok"));
        CHECK(!strcmp(sget(second.get(),"body"),"é"));
        app_cleanup(&a);
    }
    // Requests over 1 MB go out without "Expect: 100-continue": this server,
    // like many local model servers, never answers it, and libcurl would wait
    // a full second before sending the body.
    {
        App a=fresh();
        json_object_put(a.config);
        a.config=config("big-request","openai");
        J *big=obj();
        put(big,"role",str("user"));
        put(big,"content",str(std::string(1200000,'a').c_str()));
        add(a.messages,big);
        const std::string reply=model_reply(nullptr,"big ok");
        const char *responses[]={reply.c_str()};
        pid_t server=fake_server(&a,responses,1);
        const double started=monotime();
        JsonPtr result(api_complete(&a,a.config,a.messages,nullptr));
        const double took=monotime()-started;
        server_done(server);
        CHECK(result&&!strcmp(sget(result.get(),"content"),"big ok"));
        CHECK(took<0.8);
        JsonPtr request(capture(&a,0));
        CHECK(request&&!get(request.get(),"expect"));
        app_cleanup(&a);
    }
    // 1. Cross-platform sandbox backend + kernel network isolation (--no-net / sandbox_no_net).
    {
        App a=fresh();a.yes=true;
        CHECK(sandbox_net_supported());
#ifdef __linux__
        CHECK(!strcmp(sandbox_backend(),sandbox_supported()?"landlock":"seccomp"));
#elif defined(__APPLE__)
        CHECK(sandbox_supported()&&!strcmp(sandbox_backend(),"seatbelt"));
        if(const char *home=getenv("HOME");home&&*home&&strncmp(home,"/tmp",4)&&strncmp(home,"/private/tmp",12)&&access(home,W_OK)==0){
            std::string probe=std::string(home)+"/.desk-seatbelt-probe-"+std::to_string(getpid());
            unlink(probe.c_str());
            a.sandbox=true;
            JsonPtr blocked(run_command(&a,("echo nope > \""+probe+"\"").c_str(),5000));
            CHECK(iget(blocked.get(),"exit_code",0)!=0&&access(probe.c_str(),F_OK)!=0);
            a.sandbox=false;
            JsonPtr allowed(run_command(&a,("echo ok > \""+probe+"\"").c_str(),5000));
            CHECK(iget(allowed.get(),"exit_code",-1)==0&&access(probe.c_str(),F_OK)==0);
            unlink(probe.c_str());
            a.sandbox=true;
        }
#endif
        // Spin up a local TCP listener and verify bash TCP connection works without --no-net and is kernel-blocked with --no-net.
        int tcp_fd=socket(AF_INET,SOCK_STREAM,0);
        CHECK(tcp_fd>=0);
        sockaddr_in tcp_addr{};
        tcp_addr.sin_family=AF_INET;
        tcp_addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        CHECK(!bind(tcp_fd,reinterpret_cast<sockaddr *>(&tcp_addr),sizeof tcp_addr));
        socklen_t tcp_len=sizeof tcp_addr;
        CHECK(!getsockname(tcp_fd,reinterpret_cast<sockaddr *>(&tcp_addr),&tcp_len));
        CHECK(!listen(tcp_fd,8));
        const int tcp_port=ntohs(tcp_addr.sin_port);
        std::atomic<bool> stop_tcp{false};
        std::thread tcp_accepter([tcp_fd,&stop_tcp]{
            while(!stop_tcp){
                pollfd pfd{tcp_fd,POLLIN,0};
                if(poll(&pfd,1,40)<=0)continue;
                int c=accept(tcp_fd,nullptr,nullptr);
                if(c>=0)close(c);
            }
        });

        std::string connect_cmd="(exec 3<>/dev/tcp/127.0.0.1/"+std::to_string(tcp_port)+")";
        a.sandbox_no_net=false;
        JsonPtr net_ok(run_command(&a,connect_cmd.c_str(),5000));
        CHECK(iget(net_ok.get(),"exit_code",-1)==0);

        a.sandbox_no_net=true;
        JsonPtr net_blocked(run_command(&a,connect_cmd.c_str(),5000));
        CHECK(iget(net_blocked.get(),"exit_code",0)!=0);
        // Workspace writes & local pipes still succeed while network is blocked!
        JsonPtr local_ok(run_command(&a,"printf 'offline_ok' | cat > offline.txt",5000));
        CHECK(iget(local_ok.get(),"exit_code",-1)==0&&fs::exists(fs_path(std::string(a.root)+"/offline.txt")));

        stop_tcp=true;
        if(tcp_accepter.joinable())tcp_accepter.join();
        close(tcp_fd);

        auto doc_res=run_desk({"doctor","--json","--no-net","--workspace",a.root},{},"");
        JsonPtr doc_json(json_tokener_parse(doc_res.out.c_str()));
        CHECK(doc_json&&bget(doc_json.get(),"sandbox_net_support")&&bget(doc_json.get(),"sandbox_no_net"));
        CHECK(strlen(sget(doc_json.get(),"sandbox_backend"))>0);
        app_cleanup(&a);
    }

    // 2. Complete MCP Protocol: OAuth 2.0 + S256 PKCE + Dynamic Client Reg + Refresh Token + Resources + Prompts.
    {
        App a=fresh();a.yes=true;
        int mfd=socket(AF_INET,SOCK_STREAM,0);
        CHECK(mfd>=0);
        sockaddr_in maddr{};
        maddr.sin_family=AF_INET;
        maddr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        CHECK(!bind(mfd,reinterpret_cast<sockaddr *>(&maddr),sizeof maddr));
        socklen_t mlen=sizeof maddr;
        CHECK(!getsockname(mfd,reinterpret_cast<sockaddr *>(&maddr),&mlen));
        CHECK(!listen(mfd,16));
        const int mport=ntohs(maddr.sin_port);
        const std::string origin="http://127.0.0.1:"+std::to_string(mport);

        std::atomic<int> refresh_calls{0},reg_calls{0};
        std::atomic<bool> stop_mcp{false};
        std::thread mcp_srv([mfd,origin,&refresh_calls,&reg_calls,&stop_mcp]{
            auto handle=[&](int cfd){
                FILE *fp=fdopen(cfd,"r+");
                if(!fp){close(cfd);return;}
                char *line=nullptr;size_t cap=0;long clen=0;
                std::string method,path,auth_hdr;
                if(getline(&line,&cap,fp)>0){
                    char m[16]{},p[512]{};
                    if(sscanf(line,"%15s %511s",m,p)==2){method=m;path=p;}
                    while(getline(&line,&cap,fp)>0&&strcmp(line,"\r\n")&&strcmp(line,"\n")){
                        if(!strncasecmp(line,"Content-Length:",15))clen=strtol(line+15,nullptr,10);
                        if(!strncasecmp(line,"Authorization:",14)){
                            auth_hdr=line+14;
                            while(!auth_hdr.empty()&&(auth_hdr.front()==' '||auth_hdr.front()=='\t'))auth_hdr.erase(0,1);
                            while(!auth_hdr.empty()&&(auth_hdr.back()=='\r'||auth_hdr.back()=='\n'))auth_hdr.pop_back();
                        }
                    }
                }
                free(line);
                std::string body(clen>0&&clen<262144?static_cast<size_t>(clen):0,'\0');
                if(!body.empty()&&fread(body.data(),1,body.size(),fp)!=body.size()){fclose(fp);return;}
                auto reply=[&](int code,const char *reason,const std::string &json_body,const char *extra_hdr=""){
                    fprintf(fp,"HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nConnection: close\r\n%sContent-Length: %zu\r\n\r\n",
                            code,reason,extra_hdr,json_body.size());
                    fwrite(json_body.data(),1,json_body.size(),fp);
                    fflush(fp);
                };
                if(path==".well-known/oauth-authorization-server"||path=="/.well-known/oauth-authorization-server"){
                    reply(200,"OK","{\"authorization_endpoint\":\""+origin+"/authorize\",\"token_endpoint\":\""+origin+"/token\",\"registration_endpoint\":\""+origin+"/register\"}");
                }else if(path=="/register"&&method=="POST"){
                    reg_calls++;
                    reply(201,"Created","{\"client_id\":\"dyn-mcp-client\"}");
                }else if(path=="/token"&&method=="POST"){
                    if(body.find("grant_type=authorization_code")!=std::string::npos&&body.find("code=pkce-ok-code")!=std::string::npos&&body.find("code_verifier=")!=std::string::npos&&body.find("client_id=dyn-mcp-client")!=std::string::npos){
                        reply(200,"OK",R"({"access_token":"tok-initial","refresh_token":"rt-rotate-1","token_type":"Bearer","expires_in":3600})");
                    }else if(body.find("grant_type=refresh_token")!=std::string::npos&&body.find("refresh_token=rt-rotate-1")!=std::string::npos){
                        refresh_calls++;
                        reply(200,"OK",R"({"access_token":"tok-refreshed-ok","refresh_token":"rt-rotate-2","token_type":"Bearer","expires_in":3600})");
                    }else{
                        reply(400,"Bad Request",R"({"error":"invalid_grant"})");
                    }
                }else if(path=="/mcp"){
                    if(method=="DELETE"){reply(200,"OK","{}");fclose(fp);return;}
                    if(auth_hdr!="Bearer tok-refreshed-ok"){reply(401,"Unauthorized",R"({"error":"unauthorized"})");fclose(fp);return;}
                    JsonPtr rpc(json_tokener_parse(body.c_str()));
                    const std::string m=sget(rpc.get(),"method");
                    const int64_t id=json_object_get_int64(get(rpc.get(),"id"));
                    if(m=="initialize"){
                        reply(200,"OK","{\"jsonrpc\":\"2.0\",\"id\":"+std::to_string(id)+",\"result\":{\"protocolVersion\":\"2025-06-18\",\"capabilities\":{\"resources\":{},\"prompts\":{}},\"serverInfo\":{\"name\":\"docs-srv\",\"version\":\"1.0\"}}}",
                              "Mcp-Session-Id: oauth-sess-1\r\n");
                    }else if(m=="notifications/initialized"){
                        reply(202,"Accepted","{}");
                    }else if(m=="resources/list"){
                        reply(200,"OK","{\"jsonrpc\":\"2.0\",\"id\":"+std::to_string(id)+",\"result\":{\"resources\":[{\"uri\":\"mcp://arch/overview.md\",\"name\":\"Overview\",\"description\":\"System architecture doc\",\"mimeType\":\"text/markdown\"}]}}");
                    }else if(m=="resources/templates/list"){
                        reply(200,"OK","{\"jsonrpc\":\"2.0\",\"id\":"+std::to_string(id)+",\"result\":{\"resourceTemplates\":[{\"uriTemplate\":\"mcp://arch/{module}.md\",\"name\":\"Module doc\"}]}}");
                    }else if(m=="resources/read"){
                        reply(200,"OK","{\"jsonrpc\":\"2.0\",\"id\":"+std::to_string(id)+",\"result\":{\"contents\":[{\"uri\":\"mcp://arch/overview.md\",\"mimeType\":\"text/markdown\",\"text\":\"# Architecture\\nZero-dependency C++20 core.\"}]}}");
                    }else if(m=="prompts/list"){
                        reply(200,"OK","{\"jsonrpc\":\"2.0\",\"id\":"+std::to_string(id)+",\"result\":{\"prompts\":[{\"name\":\"summarize\",\"description\":\"Summarize module\",\"arguments\":[{\"name\":\"topic\",\"required\":true}]}]}}");
                    }else if(m=="prompts/get"){
                        std::string topic=sget(get(get(rpc.get(),"params"),"arguments"),"topic");
                        reply(200,"OK","{\"jsonrpc\":\"2.0\",\"id\":"+std::to_string(id)+",\"result\":{\"description\":\"Module summary prompt\",\"messages\":[{\"role\":\"user\",\"content\":{\"type\":\"text\",\"text\":\"Please audit module: "+topic+"\"}}]}}");
                    }else{
                        reply(400,"Bad Request","{}");
                    }
                }else{
                    reply(404,"Not Found","{}");
                }
                fclose(fp);
            };
            std::vector<std::thread> threads;
            while(!stop_mcp){
                pollfd pfd{mfd,POLLIN,0};
                if(poll(&pfd,1,40)<=0)continue;
                int c=accept(mfd,nullptr,nullptr);
                if(c>=0)threads.emplace_back(handle,c);
            }
            for(auto &t:threads)if(t.joinable())t.join();
        });

        std::string cfg_json="{\"mcpServers\":{\"docs-srv\":{\"url\":\""+origin+"/mcp\",\"oauth\":{}}}}";
        CHECK(mcp_import_json(a,cfg_json));

        // Run `desk mcp auth docs-srv` in a child process and complete the loopback PKCE callback!
        int out_pipe[2];CHECK(pipe(out_pipe)==0);
        pid_t auth_pid=fork();CHECK(auth_pid>=0);
        if(auth_pid==0){
            close(out_pipe[0]);
            dup2(out_pipe[1],STDOUT_FILENO);
            close(out_pipe[1]);
            setenv("DESK_OAUTH_NO_BROWSER","1",1);
            execl("./build/desk","desk","--workspace",a.root,"mcp","auth","docs-srv",static_cast<char *>(nullptr));
            _exit(127);
        }
        close(out_pipe[1]);
        std::string auth_stdout;
        double auth_deadline=monotime()+8.0;
        while(monotime()<auth_deadline&&auth_stdout.find('\n')==std::string::npos){
            pollfd pfd{out_pipe[0],POLLIN,0};
            if(poll(&pfd,1,50)<=0)continue;
            char buf[1024];ssize_t n=read(out_pipe[0],buf,sizeof buf);
            if(n<=0)break;
            auth_stdout.append(buf,static_cast<size_t>(n));
        }
        CHECK(auth_stdout.find("Authorization URL: ")!=std::string::npos);
        CHECK(auth_stdout.find("code_challenge_method=S256")!=std::string::npos);
        auto extract_q=[&](const char *key)->std::string{
            std::string needle=std::string(key)+"=";
            auto pos=auth_stdout.find(needle);
            if(pos==std::string::npos)return {};
            pos+=needle.size();
            auto end=auth_stdout.find_first_of("&\r\n ",pos);
            std::string raw=auth_stdout.substr(pos,end==std::string::npos?std::string::npos:end-pos);
            std::string dec;
            for(size_t i=0;i<raw.size();i++){
                if(raw[i]=='%'&&i+2<raw.size()){
                    char h[3]{raw[i+1],raw[i+2],0};
                    dec+=static_cast<char>(strtol(h,nullptr,16));
                    i+=2;
                }else dec+=raw[i];
            }
            return dec;
        };
        std::string redir=extract_q("redirect_uri"),st_param=extract_q("state");
        CHECK(redir.starts_with("http://127.0.0.1:")&&!st_param.empty());
        {
            CurlHandle cb(curl_easy_init());
            std::string cb_url=redir+"?code=pkce-ok-code&state="+st_param;
            auto sink=+[](char *,size_t s,size_t n,void *)->size_t{return s*n;};
            curl_easy_setopt(cb.get(),CURLOPT_URL,cb_url.c_str());
            curl_easy_setopt(cb.get(),CURLOPT_WRITEFUNCTION,sink);
            CHECK(curl_easy_perform(cb.get())==CURLE_OK);
        }
        char rem[512];while(read(out_pipe[0],rem,sizeof rem)>0){}
        close(out_pipe[0]);
        int auth_st=0;CHECK(waitpid(auth_pid,&auth_st,0)==auth_pid&&WIFEXITED(auth_st)&&WEXITSTATUS(auth_st)==0);
        CHECK(reg_calls.load()==1);

        // Force token expiry to verify automatic refresh_token rotation during mcp_prepare!
        const std::string tok_file=std::string(a.config_dir)+"/mcp_tokens.json";
        struct stat tst{};CHECK(stat(tok_file.c_str(),&tst)==0&&(tst.st_mode&0777)==0600);
        {
            char *raw_t=read_bytes(tok_file.c_str(),16384,nullptr);
            CHECK(raw_t!=nullptr);
            JsonPtr tdoc(json_tokener_parse(raw_t));free(raw_t);
            put(get(tdoc.get(),"docs-srv"),"expires_at",json_object_new_int64(1));
            const char *updated=json_object_to_json_string_ext(tdoc.get(),JSON_C_TO_STRING_PLAIN);
            CHECK(!atomic_file(tok_file.c_str(),updated,strlen(updated),0600));
        }

        CHECK(mcp_prepare(a));
        CHECK(refresh_calls.load()==1);
        auto sums=mcp_summaries(a);
        CHECK(sums.size()==1&&sums[0].resources==1&&sums[0].prompts==1&&sums[0].has_token);

        // Resources & prompts tools are available in both normal mode and Plan Mode!
        a.plan_mode=true;
        JsonPtr plan_defs(schemas(&a));
        bool saw_list_res=false,saw_read_res=false,saw_prompt=false;
        for(size_t i=0;i<alen(plan_defs.get());i++){
            const char *n=sget(get(at(plan_defs.get(),i),"function"),"name");
            if(!strcmp(n,"mcp_list_resources"))saw_list_res=true;
            if(!strcmp(n,"mcp_read_resource"))saw_read_res=true;
            if(!strcmp(n,"mcp_get_prompt"))saw_prompt=true;
        }
        CHECK(saw_list_res&&saw_read_res&&saw_prompt);
        a.plan_mode=false;

        JsonPtr empty_args(obj());
        JsonPtr lres(tool_call(&a,"mcp_list_resources",empty_args.get()));
        CHECK(!tool_failed(lres.get())&&alen(get(lres.get(),"resources"))==1&&alen(get(lres.get(),"resourceTemplates"))==1);

        JsonPtr rargs(obj());put(rargs.get(),"server",str("docs-srv"));put(rargs.get(),"uri",str("mcp://arch/overview.md"));
        JsonPtr rres(tool_call(&a,"mcp_read_resource",rargs.get()));
        CHECK(!tool_failed(rres.get())&&strstr(json_object_to_json_string_ext(rres.get(),JSON_C_TO_STRING_PLAIN),"Zero-dependency C++20 core.")!=nullptr);

        std::string exp_prompt,exp_label;
        CHECK(mcp_expand_prompt(a,"/docs-srv:summarize topic=sandbox",exp_prompt,exp_label));
        CHECK(exp_label=="/docs-srv:summarize topic=sandbox"&&exp_prompt.find("Please audit module: sandbox")!=std::string::npos);

        auto list_out=run_desk({"--workspace",a.root,"mcp","list"},{},"");
        CHECK(list_out.status==0&&list_out.out.find("oauth-authenticated")!=std::string::npos);
        auto out_logout=run_desk({"--workspace",a.root,"mcp","logout","docs-srv"},{},"");
        CHECK(out_logout.status==0);

        mcp_close(a);
        stop_mcp=true;
        if(mcp_srv.joinable())mcp_srv.join();
        close(mfd);
        app_cleanup(&a);
    }

    // 3. `desk serve` multi-client shared session daemon + Web UI + remote approval + `desk attach` + notifications.
    {
        App a=fresh();
        json_object_put(a.config);a.config=config("serve-test","openai");
        // Fake model server: 1st call invokes write_file("shared.txt", "serve_v18\n"), 2nd call replies SERVE_SHARED_OK.
        int lm=socket(AF_INET,SOCK_STREAM,0);CHECK(lm>=0);
        sockaddr_in lma{};lma.sin_family=AF_INET;lma.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        CHECK(!bind(lm,reinterpret_cast<sockaddr *>(&lma),sizeof lma));
        socklen_t lml=sizeof lma;CHECK(!getsockname(lm,reinterpret_cast<sockaddr *>(&lma),&lml));
        CHECK(!listen(lm,8));
        put(a.config,"base_url",str(("http://127.0.0.1:"+std::to_string(ntohs(lma.sin_port))+"/v1").c_str()));
        CHECK(!save_config(&a,a.config));

        std::atomic<bool> stop_lm{false};
        std::thread lm_thr([lm,&stop_lm]{
            while(!stop_lm){
                pollfd pfd{lm,POLLIN,0};
                if(poll(&pfd,1,40)<=0)continue;
                int c=accept(lm,nullptr,nullptr);if(c<0)continue;
                FILE *fp=fdopen(c,"r+");if(!fp){close(c);continue;}
                char *line=nullptr;size_t cap=0;long clen=0;
                if(getline(&line,&cap,fp)>0){
                    while(getline(&line,&cap,fp)>0&&strcmp(line,"\r\n")&&strcmp(line,"\n"))
                        if(!strncasecmp(line,"Content-Length:",15))clen=strtol(line+15,nullptr,10);
                }
                free(line);
                std::string body(clen>0&&clen<262144?static_cast<size_t>(clen):0,'\0');
                if(!body.empty()&&fread(body.data(),1,body.size(),fp)!=body.size()){fclose(fp);continue;}
                const bool has_tool=body.find("\"role\":\"tool\"")!=std::string::npos||body.find("\"role\": \"tool\"")!=std::string::npos;
                std::string resp=has_tool
                    ?R"({"choices":[{"index":0,"message":{"role":"assistant","content":"SERVE_SHARED_OK"},"finish_reason":"stop"}],"usage":{"prompt_tokens":20,"completion_tokens":5,"total_tokens":25}})"
                    :R"({"choices":[{"index":0,"message":{"role":"assistant","content":null,"tool_calls":[{"id":"w1","type":"function","function":{"name":"write_file","arguments":"{\"path\":\"shared.txt\",\"content\":\"serve_v18\\n\",\"expected_sha256\":null}"}}]},"finish_reason":"tool_calls"}],"usage":{"prompt_tokens":20,"completion_tokens":10,"total_tokens":30}})";
                fprintf(fp,"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n%s",resp.size(),resp.c_str());
                fflush(fp);fclose(fp);
            }
        });

        const std::string port_file=std::string(a.root)+"/serve.port";
        const std::string notify_file=std::string(a.root)+"/notify.jsonl";
        pid_t spid=fork();CHECK(spid>=0);
        if(spid==0){
            setenv("DESK_NOTIFY_CAPTURE",notify_file.c_str(),1);
            execl("./build/desk","desk","--workspace",a.root,"serve","--port","0","--token","tok-118","--notify","--port-file",port_file.c_str(),static_cast<char *>(nullptr));
            _exit(127);
        }
        int sport=0;
        for(int i=0;i<100&&sport<=0;i++){
            char *p=read_bytes(port_file.c_str(),32,nullptr);
            if(p){sport=atoi(p);free(p);}
            if(sport<=0)usleep(25000);
        }
        CHECK(sport>0);
        const std::string surl="http://127.0.0.1:"+std::to_string(sport);

        auto http_get=[&](const std::string &path,const char *tok,long &code_out)->std::string{
            CurlHandle h(curl_easy_init());std::string out;
            HttpHeaders hdrs;if(tok)hdrs.append(std::string("Authorization: Bearer ")+tok);
            auto wr=+[](char *ptr,size_t sz,size_t n,void *ud)->size_t{static_cast<std::string *>(ud)->append(ptr,sz*n);return sz*n;};
            curl_easy_setopt(h.get(),CURLOPT_URL,(surl+path).c_str());
            if(tok)curl_easy_setopt(h.get(),CURLOPT_HTTPHEADER,hdrs.get());
            curl_easy_setopt(h.get(),CURLOPT_WRITEFUNCTION,wr);
            curl_easy_setopt(h.get(),CURLOPT_WRITEDATA,&out);
            CHECK(curl_easy_perform(h.get())==CURLE_OK);
            curl_easy_getinfo(h.get(),CURLINFO_RESPONSE_CODE,&code_out);
            return out;
        };

        long code=0;
        std::string html=http_get("/",nullptr,code);
        CHECK(code==200&&html.find("DeskCode Serve")!=std::string::npos);
        (void)http_get("/api/sessions",nullptr,code);
        CHECK(code==401);
        std::string health=http_get("/api/health","tok-118",code);
        CHECK(code==200&&health.find(VERSION)!=std::string::npos);

        // Client B watches for pending approval on sess-1 and approves it via `desk attach --approve allow`!
        std::thread approver([&]{
            for(int i=0;i<150;i++){
                long sc=0;
                std::string snap=http_get("/api/sessions/sess-1","tok-118",sc);
                if(sc==200&&snap.find("\"pending_approval\"")!=std::string::npos){
                    auto ap=run_desk({"attach",surl,"--session","sess-1","--token","tok-118","--approve","allow"},{},"");
                    CHECK(ap.status==0);
                    return;
                }
                usleep(30000);
            }
        });

        // Client A attaches, sends prompt, and waits for SSE completion!
        auto client_a=run_desk({"attach",surl,"--session","sess-1","--token","tok-118","--json","-p","Create shared.txt"},{},"");
        if(approver.joinable())approver.join();
        CHECK(client_a.status==0);
        JsonPtr a_json(json_tokener_parse(client_a.out.c_str()));
        CHECK(a_json&&!strcmp(sget(a_json.get(),"status"),"completed")&&strstr(sget(a_json.get(),"reply"),"SERVE_SHARED_OK")!=nullptr);

        // Verify file created AND second client sees full shared transcript AND desktop notifications were captured!
        char *sh_bytes=read_bytes((std::string(a.root)+"/shared.txt").c_str(),64,nullptr);
        CHECK(sh_bytes&&!strcmp(sh_bytes,"serve_v18\n"));free(sh_bytes);

        std::string snap_after=http_get("/api/sessions/sess-1","tok-118",code);
        CHECK(code==200&&snap_after.find("Create shared.txt")!=std::string::npos&&snap_after.find("SERVE_SHARED_OK")!=std::string::npos);

        char *notif_bytes=read_bytes(notify_file.c_str(),8192,nullptr);
        CHECK(notif_bytes!=nullptr);
        std::string notif_txt(notif_bytes);free(notif_bytes);
        CHECK(notif_txt.find("DeskCode")!=std::string::npos&&notif_txt.find('\n')!=std::string::npos);

        kill(spid,SIGTERM);int sst=0;waitpid(spid,&sst,0);

        // Without a token, only requests addressed to loopback are served: a
        // DNS-rebinding page sends its own domain as Host and gets 403.
        {
            const std::string open_port_file=std::string(a.root)+"/serve-open.port";
            pid_t opid=fork();CHECK(opid>=0);
            if(opid==0){
                execl("./build/desk","desk","--workspace",a.root,"serve","--port","0","--port-file",open_port_file.c_str(),static_cast<char *>(nullptr));
                _exit(127);
            }
            int oport=0;
            for(int i=0;i<100&&oport<=0;i++){
                char *p=read_bytes(open_port_file.c_str(),32,nullptr);
                if(p){oport=atoi(p);free(p);}
                if(oport<=0)usleep(25000);
            }
            CHECK(oport>0);
            auto get_with_host=[&](const char *path,const char *host_header,long &code_out){
                CurlHandle h(curl_easy_init());std::string out;
                HttpHeaders hdrs;if(host_header)hdrs.append(host_header);
                auto wr=+[](char *ptr,size_t sz,size_t n,void *ud)->size_t{static_cast<std::string *>(ud)->append(ptr,sz*n);return sz*n;};
                curl_easy_setopt(h.get(),CURLOPT_URL,("http://127.0.0.1:"+std::to_string(oport)+path).c_str());
                curl_easy_setopt(h.get(),CURLOPT_HTTPHEADER,hdrs.get());
                curl_easy_setopt(h.get(),CURLOPT_WRITEFUNCTION,wr);
                curl_easy_setopt(h.get(),CURLOPT_WRITEDATA,&out);
                CHECK(curl_easy_perform(h.get())==CURLE_OK);
                curl_easy_getinfo(h.get(),CURLINFO_RESPONSE_CODE,&code_out);
                return out;
            };
            long oc=0;
            std::string listed=get_with_host("/api/sessions",nullptr,oc);
            CHECK(oc==200&&listed.find("sess-1")!=std::string::npos);
            (void)get_with_host("/api/sessions",("Host: localhost:"+std::to_string(oport)).c_str(),oc);
            CHECK(oc==200);
            for(const char *evil:{"Host: attacker.example:","Host: 127.0.0.1.attacker.example:","Host: localhost:1"}){
                std::string header=evil;
                if(header.back()==':')header+=std::to_string(oport);
                std::string body=get_with_host("/api/sessions/sess-1",header.c_str(),oc);
                CHECK(oc==403&&body.find("sess-1")==std::string::npos);
            }
            kill(opid,SIGTERM);int ost=0;waitpid(opid,&ost,0);
        }
        stop_lm=true;if(lm_thr.joinable())lm_thr.join();close(lm);
        app_cleanup(&a);
    }
}
static void test_cpp_optimizations(){
    // 1. SWAR valid_utf8, sanitize_utf8, display_utf8, ui_width, sha256, and exact-size read_bytes boundaries.
    {
        char *h0=sha256("",0);
        CHECK(h0&&!strcmp(h0,"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
        free(h0);
        char *h1=sha256("abc",3);
        CHECK(h1&&!strcmp(h1,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
        free(h1);

        for(size_t pad=0;pad<=16;pad++){
            std::string ascii(pad,'a');
            CHECK(valid_utf8(ascii));
            CHECK(ui_width(ascii)==static_cast<int>(pad));
            std::string cjk=ascii+"你好"+std::string(9,'z');
            CHECK(valid_utf8(cjk));
            CHECK(ui_width(cjk)==static_cast<int>(pad)+4+9);
            std::string emoji=ascii+"🚀"+std::string(8,'x');
            CHECK(valid_utf8(emoji));
            CHECK(ui_width(emoji)==static_cast<int>(pad)+2+8);
            std::string bad_overlong=ascii+std::string("\xc0\x80",2)+"tail";
            CHECK(!valid_utf8(bad_overlong));
            std::string bad_surrogate=ascii+std::string("\xed\xa0\x80",3)+"tail";
            CHECK(!valid_utf8(bad_surrogate));
            CHECK(valid_utf8(sanitize_utf8(bad_overlong)));
            CHECK(valid_utf8(sanitize_utf8(bad_surrogate)));
        }

        App a=fresh();
        const std::string empty_f=std::string(a.root)+"/empty.txt";
        const std::string exact_f=std::string(a.root)+"/exact17.txt";
        CHECK(!atomic_file(empty_f.c_str(),"",0,0600));
        CHECK(!atomic_file(exact_f.c_str(),"0123456789abcdef\n",17,0600));
        size_t len=99;
        char *eb=read_bytes(empty_f.c_str(),0,&len);
        CHECK(eb&&len==0&&eb[0]==0);free(eb);
        char *xb=read_bytes(exact_f.c_str(),17,&len);
        CHECK(xb&&len==17&&!strcmp(xb,"0123456789abcdef\n"));free(xb);
        errno=0;
        char *ob=read_bytes(exact_f.c_str(),16,&len);
        CHECK(!ob&&errno==EFBIG);

        // 2. Thread-safe extra_env hooks do not mutate parent process environ.
        CHECK(!mkdirs((std::string(a.root)+"/.desk-agent").c_str(),0700));
        const char *hooks_cfg=R"({"pre_shell":"printf '%s' \"$DESK_HOOK_CMD\" > hook_env_check.txt"})";
        CHECK(!atomic_file((std::string(a.root)+"/.desk-agent/hooks.json").c_str(),hooks_cfg,strlen(hooks_cfg),0600));
        a.yes=true;
        unsetenv("DESK_HOOK_CMD");
        std::string blocked;
        CHECK(run_pre_shell_hook(a,"echo ISOLATED_HOOK_OK",blocked));
        CHECK(getenv("DESK_HOOK_CMD")==nullptr);
        char *hb=read_bytes((std::string(a.root)+"/hook_env_check.txt").c_str(),128,nullptr);
        CHECK(hb&&!strcmp(hb,"echo ISOLATED_HOOK_OK"));free(hb);
        app_cleanup(&a);
    }

    // 3. Per-session cancellation in `desk serve`: cancelling sess-1 must NOT kill the daemon or sibling sessions.
    {
        App a=fresh();
        json_object_put(a.config);a.config=config("serve-cancel","openai");
        int lm=socket(AF_INET,SOCK_STREAM,0);CHECK(lm>=0);
        sockaddr_in lma{};lma.sin_family=AF_INET;lma.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        CHECK(!bind(lm,reinterpret_cast<sockaddr *>(&lma),sizeof lma));
        socklen_t lml=sizeof lma;CHECK(!getsockname(lm,reinterpret_cast<sockaddr *>(&lma),&lml));
        CHECK(!listen(lm,8));
        put(a.config,"base_url",str(("http://127.0.0.1:"+std::to_string(ntohs(lma.sin_port))+"/v1").c_str()));
        CHECK(!save_config(&a,a.config));

        std::atomic<bool> stop_lm{false};
        std::thread lm_thr([lm,&stop_lm]{
            while(!stop_lm){
                pollfd pfd{lm,POLLIN,0};
                if(poll(&pfd,1,40)<=0)continue;
                int c=accept(lm,nullptr,nullptr);if(c<0)continue;
                FILE *fp=fdopen(c,"r+");if(!fp){close(c);continue;}
                char *line=nullptr;size_t cap=0;long clen=0;
                if(getline(&line,&cap,fp)>0){
                    while(getline(&line,&cap,fp)>0&&strcmp(line,"\r\n")&&strcmp(line,"\n"))
                        if(!strncasecmp(line,"Content-Length:",15))clen=strtol(line+15,nullptr,10);
                }
                free(line);
                std::string body(clen>0&&clen<262144?static_cast<size_t>(clen):0,'\0');
                if(!body.empty()&&fread(body.data(),1,body.size(),fp)!=body.size()){fclose(fp);continue;}
                const bool want_approval=body.find("WAIT_APPROVAL")!=std::string::npos&&body.find("\"role\":\"tool\"")==std::string::npos;
                std::string resp=want_approval
                    ?R"({"choices":[{"index":0,"message":{"role":"assistant","content":null,"tool_calls":[{"id":"c1","type":"function","function":{"name":"write_file","arguments":"{\"path\":\"never.txt\",\"content\":\"x\\n\",\"expected_sha256\":null}"}}]},"finish_reason":"tool_calls"}],"usage":{"prompt_tokens":10,"completion_tokens":5,"total_tokens":15}})"
                    :R"({"choices":[{"index":0,"message":{"role":"assistant","content":"SESS2_ALIVE"},"finish_reason":"stop"}],"usage":{"prompt_tokens":10,"completion_tokens":5,"total_tokens":15}})";
                fprintf(fp,"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n%s",resp.size(),resp.c_str());
                fflush(fp);fclose(fp);
            }
        });

        const std::string port_file=std::string(a.root)+"/serve_cancel.port";
        pid_t spid=fork();CHECK(spid>=0);
        if(spid==0){
            execl("./build/desk","desk","--workspace",a.root,"serve","--port","0","--token","tok-opt","--port-file",port_file.c_str(),static_cast<char *>(nullptr));
            _exit(127);
        }
        int sport=0;
        for(int i=0;i<100&&sport<=0;i++){
            char *p=read_bytes(port_file.c_str(),32,nullptr);
            if(p){sport=atoi(p);free(p);}
            if(sport<=0)usleep(25000);
        }
        CHECK(sport>0);
        const std::string surl="http://127.0.0.1:"+std::to_string(sport);

        auto http_req=[&](const char *method,const std::string &path,const std::string &payload,long &code_out)->std::string{
            CurlHandle h(curl_easy_init());std::string out;
            HttpHeaders hdrs;
            hdrs.append("Authorization: Bearer tok-opt");
            hdrs.append("Content-Type: application/json");
            auto wr=+[](char *ptr,size_t sz,size_t n,void *ud)->size_t{static_cast<std::string *>(ud)->append(ptr,sz*n);return sz*n;};
            curl_easy_setopt(h.get(),CURLOPT_URL,(surl+path).c_str());
            curl_easy_setopt(h.get(),CURLOPT_HTTPHEADER,hdrs.get());
            curl_easy_setopt(h.get(),CURLOPT_WRITEFUNCTION,wr);
            curl_easy_setopt(h.get(),CURLOPT_WRITEDATA,&out);
            if(!strcmp(method,"POST")){
                curl_easy_setopt(h.get(),CURLOPT_POST,1L);
                curl_easy_setopt(h.get(),CURLOPT_POSTFIELDS,payload.c_str());
                curl_easy_setopt(h.get(),CURLOPT_POSTFIELDSIZE,static_cast<long>(payload.size()));
            }
            CHECK(curl_easy_perform(h.get())==CURLE_OK);
            curl_easy_getinfo(h.get(),CURLINFO_RESPONSE_CODE,&code_out);
            return out;
        };

        std::thread canceller([&]{
            for(int i=0;i<150;i++){
                long sc=0;
                std::string snap=http_req("GET","/api/sessions/sess-1","",sc);
                if(sc==200&&snap.find("\"pending_approval\"")!=std::string::npos){
                    long cc=0;
                    std::string cr=http_req("POST","/api/sessions/sess-1/cancel","{}",cc);
                    CHECK(cc==200&&cr.find("\"cancelled\":true")!=std::string::npos);
                    return;
                }
                usleep(25000);
            }
        });

        auto c1=run_desk({"attach",surl,"--session","sess-1","--token","tok-opt","--json","-p","WAIT_APPROVAL"},{},"");
        if(canceller.joinable())canceller.join();
        CHECK(c1.status!=0);
        JsonPtr j1(json_tokener_parse(c1.out.c_str()));
        CHECK(j1&&!strcmp(sget(j1.get(),"status"),"cancelled"));

        // Daemon must still be alive and able to create + run sess-2!
        long hc=0;
        std::string health=http_req("GET","/api/health","",hc);
        CHECK(hc==200&&health.find("\"ok\":true")!=std::string::npos);

        long sc2=0;
        std::string created=http_req("POST","/api/sessions","{\"mode\":\"full\"}",sc2);
        CHECK(sc2==201&&created.find("sess-2")!=std::string::npos);

        auto c2=run_desk({"attach",surl,"--session","sess-2","--token","tok-opt","--json","-p","QUICK_OK"},{},"");
        CHECK(c2.status==0);
        JsonPtr j2(json_tokener_parse(c2.out.c_str()));
        CHECK(j2&&!strcmp(sget(j2.get(),"status"),"completed")&&strstr(sget(j2.get(),"reply"),"SESS2_ALIVE")!=nullptr);

        kill(spid,SIGTERM);int sst=0;waitpid(spid,&sst,0);
        stop_lm=true;if(lm_thr.joinable())lm_thr.join();close(lm);
        app_cleanup(&a);
    }
}
static void test_session_events(){
    using namespace session_events;
    // Line diffs: counts and unified hunks, including a missing final newline.
    {
        const auto stat=diff_stat("a\nb\nc\n","a\nB\nc\nd\n");
        CHECK(stat.added==2&&stat.removed==1);
        const std::string diff=unified_diff("a\nb\nc\n","a\nB\nc\nd\n","f.txt");
        CHECK(diff=="--- a/f.txt\n+++ b/f.txt\n@@ -1,3 +1,4 @@\n a\n-b\n+B\n c\n+d\n");
        CHECK(unified_diff("","x\ny\n","new.txt",false,true)=="--- /dev/null\n+++ b/new.txt\n@@ -0,0 +1,2 @@\n+x\n+y\n");
        CHECK(unified_diff("keep\n","keep","n.txt")=="--- a/n.txt\n+++ b/n.txt\n@@ -1,1 +1,1 @@\n-keep\n+keep\n\\ No newline at end of file\n");
        CHECK(diff_stat("same\n","same\n").added==0&&diff_stat("same\n","same\n").removed==0);
        CHECK(unified_diff(std::string("a\0b",3),"ab","bin").find("Binary files differ")!=std::string::npos);
        // Far-apart changes become separate hunks; close ones merge.
        std::string before,after;
        for(int i=1;i<=30;i++){before+="line"+std::to_string(i)+"\n";after+=(i==2||i==28?"LINE":"line")+std::to_string(i)+"\n";}
        const std::string split=unified_diff(before,after,"long.txt");
        CHECK(split.find("@@ -1,5 +1,5 @@")!=std::string::npos&&split.find("@@ -25,6 +25,6 @@")!=std::string::npos);
        bool truncated=false;
        CHECK(unified_diff(before,after,"long.txt",true,true,3,80,&truncated).find("Diff truncated")!=std::string::npos&&truncated);
        // Many scattered edits still give exact counts.
        std::string many_before,many_after;
        for(int i=0;i<3000;i++){many_before+=std::to_string(i)+"\n";many_after+=(i%7==0?"x":"")+std::to_string(i)+"\n";}
        const auto many=diff_stat(many_before,many_after);
        CHECK(many.added==429&&many.removed==429);
    }
    CHECK(strip_ansi("\033[38;5;174m- old\033[0m\n\033]8;;x\aok")=="- old\nok");
    CHECK(clip("one\ntwo",80)=="one two");
    CHECK(!strcmp(tool_kind("write_file"),"edit")&&!strcmp(risk_class("web_fetch",0),"network")&&!strcmp(risk_class("desktop_action",0),"desktop"));
    {
        JsonPtr options(permission_options(static_cast<int>(Operation::Shell)));
        CHECK(alen(options.get())==3&&!strcmp(sget(at(options.get(),1),"optionId"),"allow_always"));
        JsonPtr plain(permission_options(static_cast<int>(Operation::Other)));
        CHECK(alen(plain.get())==2);
    }
    // History messages as display entries, with tool outcomes.
    {
        JsonPtr messages(json_tokener_parse(R"([{"role":"user","content":"hi","_turn":"t1"},
            {"role":"assistant","content":null,"tool_calls":[{"id":"c1","type":"function","function":{"name":"read_file","arguments":"{\"path\":\"a.txt\"}"}}]},
            {"role":"tool","tool_call_id":"c1","content":"{\"error\":\"missing\"}"},
            {"role":"assistant","content":"done"}])"));
        JsonPtr entries(transcript_entries(messages.get()));
        CHECK(alen(entries.get())==3);
        CHECK(!strcmp(sget(at(entries.get(),0),"turn_id"),"t1"));
        CHECK(!strcmp(sget(at(entries.get(),1),"title"),"Read a.txt")&&!strcmp(sget(at(entries.get(),1),"status"),"failed"));
        CHECK(!strcmp(sget(at(entries.get(),2),"text"),"done"));
    }
    // A terminal worker leaves a conversation that desk serve holds alone,
    // and this terminal's own workers do not count as someone else.
    {
        App a=fresh();json_object_put(a.config);a.config=config("lock-worker","openai");
        char cid[33];id_string(cid);
        CHECK(history_save(a,cid,"Locked",a.config,false,"ask"));
        CHECK(conversation_user(a,cid).empty());
        {
            ConversationLock held;
            CHECK(held.acquire(a,cid,"serve"));
            CHECK(conversation_user(a,cid)=="serve");
            Tasks jobs("./build/desk");
            a.conversation_id=cid;
            a.conversation_worker=true;
            const int id=jobs.start(a,"continue here");
            CHECK(id>0&&await_state(jobs,id,"失败",20));
            CHECK(jobs.output(id).find(conversation_busy_text("serve"))!=std::string::npos);
            JsonPtr record(history_read(a,cid));
            CHECK(!record||alen(get(record.get(),"transcript"))==0);
            a.conversation_id.clear();
            a.conversation_worker=false;
        }
        int ready[2],release[2];CHECK(!pipe(ready)&&!pipe(release));
        pid_t worker=fork();CHECK(worker>=0);
        if(!worker){
            close(ready[0]);close(release[1]);
            ConversationLock mine;
            if(!mine.acquire(a,cid,"terminal",static_cast<long long>(getppid())))_exit(1);
            if(write(ready[1],"r",1)!=1)_exit(1);
            char wait_byte;
            while(read(release[0],&wait_byte,1)>0){}
            _exit(0);
        }
        close(ready[1]);close(release[0]);
        char byte=0;CHECK(read(ready[0],&byte,1)==1&&byte=='r');
        CHECK(conversation_user(a,cid,current_process_id()).empty());
        CHECK(conversation_user(a,cid,0)=="terminal");
        close(ready[0]);close(release[1]);
        int status=0;CHECK(waitpid(worker,&status,0)==worker&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
        CHECK(conversation_user(a,cid).empty());
        app_cleanup(&a);
    }
    // Streamed Anthropic thinking reaches the observer and goes back to the
    // API unchanged, signature included, ahead of the tool call it led to.
    {
        App a=fresh();json_object_put(a.config);a.config=config("thinking-stream","anthropic");
        const std::string first=
            "data: {\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":3,\"output_tokens\":1}}}\n\n"
            "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\",\"signature\":\"\"}}\n\n"
            "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"weigh \"}}\n\n"
            "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"options\"}}\n\n"
            "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"signature_delta\",\"signature\":\"sig-abc\"}}\n\n"
            "data: {\"type\":\"content_block_stop\",\"index\":0}\n\n"
            "data: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"redacted_thinking\",\"data\":\"opaque\"}}\n\n"
            "data: {\"type\":\"content_block_stop\",\"index\":1}\n\n"
            "data: {\"type\":\"content_block_start\",\"index\":2,\"content_block\":{\"type\":\"tool_use\",\"id\":\"t1\",\"name\":\"write_file\",\"input\":{}}}\n\n"
            "data: {\"type\":\"content_block_delta\",\"index\":2,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"path\\\":\\\"thought.txt\\\",\\\"content\\\":\\\"ok\\\",\\\"expected_sha256\\\":null}\"}}\n\n"
            "data: {\"type\":\"content_block_stop\",\"index\":2}\n\n"
            "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"},\"usage\":{\"output_tokens\":9}}\n\n"
            "data: {\"type\":\"message_stop\"}\n\n";
        const char *done=R"({"stop_reason":"end_turn","content":[{"type":"text","text":"THINK_OK"}]})";
        const char *responses[]={first.c_str(),done};
        pid_t server=fake_server(&a,responses,2);
        std::string thoughts;
        a.reasoning_observer=[&](const std::string &part){thoughts+=part;};
        CHECK(run_task(&a,"write a file")==0);
        a.reasoning_observer=nullptr;
        server_done(server);
        CHECK(thoughts=="weigh options");
        JsonPtr second(capture(&a,1));
        J *messages=get(get(second.get(),"body"),"messages"),*assistant=nullptr;
        for(size_t i=0;i<alen(messages);i++)if(!strcmp(sget(at(messages,i),"role"),"assistant"))assistant=at(messages,i);
        J *blocks=get(assistant,"content");
        CHECK(alen(blocks)==3);
        CHECK(!strcmp(sget(at(blocks,0),"type"),"thinking")&&!strcmp(sget(at(blocks,0),"thinking"),"weigh options")&&!strcmp(sget(at(blocks,0),"signature"),"sig-abc"));
        CHECK(!strcmp(sget(at(blocks,1),"type"),"redacted_thinking")&&!strcmp(sget(at(blocks,1),"data"),"opaque"));
        CHECK(!strcmp(sget(at(blocks,2),"type"),"tool_use")&&!strcmp(sget(get(at(blocks,2),"input"),"path"),"thought.txt"));
        app_cleanup(&a);
    }
}

namespace {
struct SseEvent {std::uint64_t id=0;std::string name;JsonPtr data;};
// Collects one session's server-sent events on a thread.
struct SseCollector {
    std::mutex mutex;
    std::condition_variable cv;
    std::vector<SseEvent> events;
    std::string buffer,name,data;
    std::uint64_t id=0;
    std::atomic<bool> stop{false};
    std::thread thread;
    void start(const std::string &url,const std::string &token,const std::string &last_id=""){
        thread=std::thread([this,url,token,last_id]{
            CurlHandle h(curl_easy_init());
            HttpHeaders headers;
            headers.append("Authorization: Bearer "+token);
            if(!last_id.empty())headers.append("Last-Event-ID: "+last_id);
            auto writer=+[](char *ptr,size_t size,size_t count,void *user)->size_t{
                auto *self=static_cast<SseCollector *>(user);
                std::lock_guard lock(self->mutex);
                self->buffer.append(ptr,size*count);
                for(size_t end;(end=self->buffer.find('\n'))!=std::string::npos;){
                    std::string line=self->buffer.substr(0,end);
                    self->buffer.erase(0,end+1);
                    if(line.empty()){
                        if(!self->name.empty()){
                            SseEvent event;event.id=self->id;event.name=self->name;event.data.reset(json_tokener_parse(self->data.c_str()));
                            self->events.push_back(std::move(event));
                            self->cv.notify_all();
                        }
                        self->name.clear();self->data.clear();
                    }else if(line.starts_with("id: "))self->id=strtoull(line.c_str()+4,nullptr,10);
                    else if(line.starts_with("event: "))self->name=line.substr(7);
                    else if(line.starts_with("data: "))self->data+=line.substr(6);
                }
                return size*count;
            };
            auto progress=+[](void *user,curl_off_t,curl_off_t,curl_off_t,curl_off_t)->int{return static_cast<SseCollector *>(user)->stop.load()?1:0;};
            curl_easy_setopt(h.get(),CURLOPT_URL,url.c_str());
            curl_easy_setopt(h.get(),CURLOPT_HTTPHEADER,headers.get());
            curl_easy_setopt(h.get(),CURLOPT_WRITEFUNCTION,writer);
            curl_easy_setopt(h.get(),CURLOPT_WRITEDATA,this);
            curl_easy_setopt(h.get(),CURLOPT_XFERINFOFUNCTION,progress);
            curl_easy_setopt(h.get(),CURLOPT_XFERINFODATA,this);
            curl_easy_setopt(h.get(),CURLOPT_NOPROGRESS,0L);
            curl_easy_setopt(h.get(),CURLOPT_TIMEOUT,120L);
            curl_easy_perform(h.get());
        });
    }
    // Waits until pred holds for some event; returns its index or -1.
    int wait(const std::function<bool(const SseEvent &)> &pred,double seconds=20,size_t from=0){
        std::unique_lock lock(mutex);
        const auto until=std::chrono::steady_clock::now()+std::chrono::duration<double>(seconds);
        for(;;){
            for(size_t i=from;i<events.size();i++)if(pred(events[i]))return static_cast<int>(i);
            if(cv.wait_until(lock,until)==std::cv_status::timeout){
                for(size_t i=from;i<events.size();i++)if(pred(events[i]))return static_cast<int>(i);
                return -1;
            }
        }
    }
    size_t size(){std::lock_guard lock(mutex);return events.size();}
    void finish(){stop=true;if(thread.joinable())thread.join();}
    ~SseCollector(){finish();}
};
bool is_update(const SseEvent &event,const char *kind){
    return event.name=="update"&&!strcmp(sget(get(event.data.get(),"update"),"sessionUpdate"),kind);
}
}

static void test_serve_v2(){
    App a=fresh();
    json_object_put(a.config);a.config=config("serve-v2","openai");
    int lm=socket(AF_INET,SOCK_STREAM,0);CHECK(lm>=0);
    sockaddr_in lma{};lma.sin_family=AF_INET;lma.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    CHECK(!bind(lm,reinterpret_cast<sockaddr *>(&lma),sizeof lma));
    socklen_t lml=sizeof lma;CHECK(!getsockname(lm,reinterpret_cast<sockaddr *>(&lma),&lml));
    CHECK(!listen(lm,8));
    const std::string model_host="http://127.0.0.1:"+std::to_string(ntohs(lma.sin_port));
    put(a.config,"base_url",str((model_host+"/v1").c_str()));
    CHECK(!save_config(&a,a.config));
    {
        // Secrets that no response may carry; disabled so nothing starts.
        JsonPtr servers(json_tokener_parse(R"({"local":{"command":"/bin/false","args":["--secret-arg-value"],"env":{"SECRET_TOKEN":"mcp-env-secret"},"disabled":true},
            "remote":{"url":"https://mcp.example.com/path?key=urlquerysecret","headers":{"Authorization":"Bearer mcp-header-secret"},"disabled":true}})"));
        CHECK(mcp_save(a,servers.get()));
    }
    static const unsigned char tiny_png[]={
        0x89,'P','N','G',0x0d,0x0a,0x1a,0x0a,
        0x00,0x00,0x00,0x0d,'I','H','D','R',0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x01,
        0x08,0x02,0x00,0x00,0x00,0x90,0x77,0x53,0xde,0x00,0x00,0x00,0x00,'I','E','N','D',0xae,0x42,0x60,0x82
    };

    // Scripted model: the marker in the latest request decides the reply.
    std::mutex bodies_mutex;
    std::vector<std::string> bodies;
    // Authorization headers of model-list requests ("" when none was sent).
    std::vector<std::string> list_auth;
    std::atomic<bool> stop_lm{false};
    // Opening statements of a discussion being asked for right now, and the
    // most there ever were at once; how many reviews were asked for.
    std::atomic<int> openings{0},most_openings{0},reviews{0};
    std::thread lm_thr([&]{
        std::atomic<int> calls{0};
        std::vector<std::thread> answering;
        while(!stop_lm){
            pollfd pfd{lm,POLLIN,0};
            if(poll(&pfd,1,40)<=0)continue;
            int c=accept(lm,nullptr,nullptr);if(c<0)continue;
            answering.emplace_back([&,c]{
            FILE *fp=fdopen(c,"r+");if(!fp){close(c);return;}
            char *line=nullptr;size_t cap=0;long clen=0;
            std::string request_line,auth;
            if(getline(&line,&cap,fp)>0){
                request_line=line;
                while(getline(&line,&cap,fp)>0&&strcmp(line,"\r\n")&&strcmp(line,"\n")){
                    if(!strncasecmp(line,"Content-Length:",15))clen=strtol(line+15,nullptr,10);
                    if(!strncasecmp(line,"Authorization:",14))auth=line+14;
                }
            }
            free(line);
            if(request_line.starts_with("GET ")&&request_line.find("/models")!=std::string::npos){
                {std::lock_guard lock(bodies_mutex);list_auth.push_back(auth);}
                const std::string list=R"({"data":[{"id":"listed-model","context_length":131072},{"id":"other-model"}]})";
                fprintf(fp,"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n%s",list.size(),list.c_str());
                fflush(fp);fclose(fp);
                return;
            }
            std::string body(clen>0&&clen<8000000?static_cast<size_t>(clen):0,'\0');
            if(!body.empty()&&fread(body.data(),1,body.size(),fp)!=body.size()){fclose(fp);return;}
            {std::lock_guard lock(bodies_mutex);bodies.push_back(body);}
            JsonPtr request(json_tokener_parse(body.c_str()));
            J *messages=get(request.get(),"messages");
            const bool after_tool=alen(messages)&&!strcmp(sget(at(messages,alen(messages)-1),"role"),"tool");
            std::string latest,first;
            for(size_t i=0;i<alen(messages);i++){
                J *m=at(messages,i);
                if(strcmp(sget(m,"role"),"user"))continue;
                latest=json_object_to_json_string_ext(m,JSON_C_TO_STRING_PLAIN);
                if(first.empty())first=latest;
            }
            std::string text,tool,tool_args,reasoning;
            bool hung_up=false;
            auto has=[&](const char *marker){return latest.find(marker)!=std::string::npos;};
            const std::string model_name=sget(request.get(),"model");
            std::string system_text;
            for(size_t i=0;i<alen(messages);i++)if(!strcmp(sget(at(messages,i),"role"),"system"))system_text=sget(at(messages,i),"content");
            const bool opening=has("DISCUSS_IT")&&(has("The discussion starts")||has("讨论开始"));
            if(opening){
                // Holds each opening until another arrives: only speakers
                // asked at the same time get past it quickly.
                const int now=++openings;
                for(int seen=most_openings.load();seen<now&&!most_openings.compare_exchange_weak(seen,now););
                for(int i=0;i<40&&most_openings<2;i++)std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            // The first try at a conclusion asks for a tool nobody offered.
            if(has("Close this discussion")||has("请你收尾这次讨论")){tool="write_file";tool_args=R"({"path":"conclusion.txt","content":"x\n","expected_sha256":null})";}
            else if(has("Tools cannot be used here")||has("这里不能使用工具"))text="THE_CONCLUSION";
            else if(opening)text=model_name+"_OPENS";
            else if(has("DISCUSS_IT")&&(has("Round 2 of the discussion")||has("讨论进入第 2 轮")))text=model_name+"_ANSWERS";
            else if(model_name=="member-model"&&(system_text.find("Verdict: pass")!=std::string::npos||system_text.find("结论：通过")!=std::string::npos))
                text=reviews++==0?"**Verdict: changes needed**\n- REVIEW_ISSUE":"Verdict: pass\nREVIEW_FINE";
            else if(model_name=="member-model"||model_name=="member-chat"){
                // A member: whom it plays comes from its system prompt, the
                // request from the last user line of the transcript it reads.
                // serve may speak either language.
                size_t user_at=latest.rfind("[User] ");
                if(const size_t zh=latest.rfind("[用户] ");zh!=std::string::npos&&(user_at==std::string::npos||zh>user_at))user_at=zh;
                const std::string current=user_at==std::string::npos?latest:latest.substr(user_at);
                auto asks=[&](const char *marker){return current.find(marker)!=std::string::npos;};
                const std::string speaker=system_text.substr(0,system_text.find('\n'));
                if(speaker.find("Builder")!=std::string::npos){
                    if(asks("BUILD_IT")){if(after_tool)text="BUILT";else{tool="write_file";tool_args=R"({"path":"member-built.txt","content":"built\n","expected_sha256":null})";}}
                    else text="BUILDER_SAYS";
                }else if(speaker.find("Reviewer")!=std::string::npos){
                    if(asks("SLOW_MEMBER")){
                        // Answers late, unless the caller hangs up first.
                        for(int i=0;i<60&&!hung_up;i++){
                            pollfd wait{c,POLLIN,0};
                            char byte=0;
                            if(poll(&wait,1,50)>0&&recv(c,&byte,1,MSG_PEEK|MSG_DONTWAIT)<=0)hung_up=true;
                        }
                        text="REVIEWER_LATE";
                    }
                    else if(asks("WRITE_ATTEMPT")){if(after_tool)text="REVIEWER_BLOCKED";else{tool="write_file";tool_args=R"({"path":"member.txt","content":"x\n","expected_sha256":null})";}}
                    else text="REVIEWER_SAYS";
                }else text=asks("ASK_TESTER")?"TESTER_SAYS @Reviewer":"TESTER_SAYS";
            }
            else if(has("Summarize this conversation"))text="SUMMARY_OF_WORK";
            else if(has("asked for in the review")||has("审核意见修改")){if(after_tool)text="FIX_DONE";else{tool="write_file";tool_args=R"({"path":"review-fix.txt","content":"two\n","expected_sha256":null})";}}
            else if(has("REVIEW_FLOW")){if(after_tool)text="REVIEW_DONE";else{tool="write_file";tool_args=R"({"path":"review.txt","content":"one\n","expected_sha256":null})";}}
            else if(first.find("research subagent")!=std::string::npos)text="SUB_FINDINGS";
            else if(has("EDIT_FLOW")){if(after_tool)text="EDIT_DONE";else{tool="write_file";tool_args=R"({"path":"v2.txt","content":"alpha\n","expected_sha256":null})";}}
            else if(has("DENY_FLOW")){if(after_tool)text="ADJUSTED";else{tool="run_shell";tool_args=R"({"command":"touch denied.txt"})";}}
            else if(has("THINK_FLOW")){reasoning="pondering deeply";text="THOUGHT_DONE";}
            else if(has("SLOW_FLOW")){if(after_tool)text="SLOW_DONE";else{tool="run_shell";tool_args=R"({"command":"sleep 2"})";}}
            else if(has("SUB_FLOW")){if(after_tool)text="SUB_DONE";else{tool="delegate_task";tool_args=R"({"agent":"research","prompt":"look around"})";}}
            else if(has("ATTACH_FLOW"))text=has("image_url")&&has("referenced_file")?"SAW_IMAGE":"NO_IMAGE";
            else text="OK";
            if(hung_up){fclose(fp);return;}
            const std::string call_id="call-"+std::to_string(++calls);
            std::string resp,type;
            if(bget(request.get(),"stream")){
                type="text/event-stream";
                auto chunk=[&](J *delta,const char *finish){
                    JsonPtr event(obj());
                    J *choices=arr(),*choice=obj();
                    put(choice,"index",json_object_new_int(0));
                    put(choice,"delta",delta);
                    if(finish)put(choice,"finish_reason",str(finish));
                    add(choices,choice);
                    put(event.get(),"choices",choices);
                    if(finish)put(event.get(),"usage",json_tokener_parse(R"({"prompt_tokens":20,"completion_tokens":5,"total_tokens":25})"));
                    resp+="data: "+std::string(json_object_to_json_string_ext(event.get(),JSON_C_TO_STRING_PLAIN))+"\n\n";
                };
                if(!reasoning.empty()){J *d=obj();put(d,"reasoning_content",str(reasoning.c_str()));chunk(d,nullptr);}
                if(!text.empty()){J *d=obj();put(d,"content",str(text.c_str()));chunk(d,nullptr);}
                if(!tool.empty()){
                    J *d=obj(),*calls_arr=arr(),*call=obj(),*fn=obj();
                    put(call,"index",json_object_new_int(0));put(call,"id",str(call_id.c_str()));put(call,"type",str("function"));
                    put(fn,"name",str(tool.c_str()));put(fn,"arguments",str(tool_args.c_str()));put(call,"function",fn);
                    add(calls_arr,call);put(d,"tool_calls",calls_arr);chunk(d,nullptr);
                }
                chunk(obj(),tool.empty()?"stop":"tool_calls");
                resp+="data: [DONE]\n\n";
            }else{
                type="application/json";
                JsonPtr out(obj());
                J *choices=arr(),*choice=obj(),*message=obj();
                put(message,"role",str("assistant"));
                put(message,"content",text.empty()?nullptr:str(text.c_str()));
                if(!tool.empty()){
                    J *calls_arr=arr(),*call=obj(),*fn=obj();
                    put(call,"id",str(call_id.c_str()));put(call,"type",str("function"));
                    put(fn,"name",str(tool.c_str()));put(fn,"arguments",str(tool_args.c_str()));put(call,"function",fn);
                    add(calls_arr,call);put(message,"tool_calls",calls_arr);
                }
                put(choice,"message",message);
                put(choice,"finish_reason",str(tool.empty()?"stop":"tool_calls"));
                add(choices,choice);
                put(out.get(),"choices",choices);
                put(out.get(),"usage",json_tokener_parse(R"({"prompt_tokens":20,"completion_tokens":5,"total_tokens":25})"));
                resp=json_object_to_json_string_ext(out.get(),JSON_C_TO_STRING_PLAIN);
            }
            fprintf(fp,"HTTP/1.1 200 OK\r\nContent-Type: %s\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n%s",type.c_str(),resp.size(),resp.c_str());
            fflush(fp);fclose(fp);
            if(opening)--openings;
            });
        }
        for(auto &one:answering)one.join();
    });
    auto model_saw=[&](const char *needle){
        std::lock_guard lock(bodies_mutex);
        return std::any_of(bodies.begin(),bodies.end(),[&](const std::string &b){return b.find(needle)!=std::string::npos;});
    };

    const std::string token="tok-v2-secret-value";
    auto start_serve=[&](const std::string &tag,int &port)->pid_t{
        const std::string port_file=std::string(a.root)+"/serve-"+tag+".port";
        const std::string log_file=std::string(a.root)+"/serve-"+tag+".log";
        pid_t pid=fork();CHECK(pid>=0);
        if(!pid){
            int log=open(log_file.c_str(),O_CREAT|O_WRONLY|O_TRUNC,0600);
            if(log>=0){dup2(log,2);close(log);}
            setenv("DESK_SERVE_TOKEN",token.c_str(),1);
            execl("./build/desk","desk","--no-sandbox","--lang","en","--workspace",a.root,"serve","--port","0","--port-file",port_file.c_str(),static_cast<char *>(nullptr));
            _exit(127);
        }
        port=0;
        for(int i=0;i<200&&port<=0;i++){
            char *p=read_bytes(port_file.c_str(),32,nullptr);
            if(p){port=atoi(p);free(p);}
            if(port<=0)usleep(25000);
        }
        CHECK(port>0);
        return pid;
    };
    int port=0;
    pid_t spid=start_serve("one",port);
    std::string base="http://127.0.0.1:"+std::to_string(port);
    auto http=[&](const char *method,const std::string &path,const std::string &payload,long &code)->std::string{
        CurlHandle h(curl_easy_init());std::string out;
        HttpHeaders hdrs;
        hdrs.append("Authorization: Bearer "+token);
        hdrs.append("Content-Type: application/json");
        auto wr=+[](char *ptr,size_t sz,size_t n,void *ud)->size_t{static_cast<std::string *>(ud)->append(ptr,sz*n);return sz*n;};
        curl_easy_setopt(h.get(),CURLOPT_URL,(base+path).c_str());
        curl_easy_setopt(h.get(),CURLOPT_HTTPHEADER,hdrs.get());
        curl_easy_setopt(h.get(),CURLOPT_WRITEFUNCTION,wr);
        curl_easy_setopt(h.get(),CURLOPT_WRITEDATA,&out);
        curl_easy_setopt(h.get(),CURLOPT_TIMEOUT,120L);
        if(strcmp(method,"GET"))curl_easy_setopt(h.get(),CURLOPT_CUSTOMREQUEST,method);
        if(!strcmp(method,"POST")||!strcmp(method,"PATCH")){
            curl_easy_setopt(h.get(),CURLOPT_POSTFIELDS,payload.c_str());
            curl_easy_setopt(h.get(),CURLOPT_POSTFIELDSIZE,static_cast<long>(payload.size()));
        }
        CHECK(curl_easy_perform(h.get())==CURLE_OK);
        curl_easy_getinfo(h.get(),CURLINFO_RESPONSE_CODE,&code);
        return out;
    };
    auto json_of=[](const std::string &text){JsonPtr doc(json_tokener_parse(text.c_str()));CHECK(doc);return doc;};
    long code=0;

    JsonPtr health=json_of(http("GET","/api/health","",code));
    CHECK(code==200&&iget(health.get(),"protocol",0)==2);
    CHECK(json_object_to_json_string(get(health.get(),"capabilities"))!=nullptr&&std::string(json_object_to_json_string(get(health.get(),"capabilities"))).find("events.replay")!=std::string::npos);

    http("POST","/api/sessions",R"({"profile":"no-such-profile"})",code);
    CHECK(code==400);
    http("POST","/api/sessions",R"({"cwd":"/no/such/dir"})",code);
    CHECK(code==400);
    JsonPtr created=json_of(http("POST","/api/sessions",R"({"mode":"ask","profile":"serve-v2"})",code));
    CHECK(code==201);
    J *session=get(created.get(),"session");
    const std::string sid=sget(session,"id"),cid=sget(session,"conversation_id");
    CHECK(history_valid_id(cid)&&!bget(session,"saved")&&!strcmp(sget(session,"workspace"),a.root));
    // Nothing is saved before the first request.
    {JsonPtr none(history_meta(a,cid));CHECK(!none);}

    SseCollector events;
    events.start(base+"/api/sessions/"+sid+"/events",token);
    CHECK(events.wait([](const SseEvent &e){return e.name=="snapshot";})>=0);
    auto wait_done=[&](const std::string &turn,const char *status="completed"){
        const int at_done=events.wait([&](const SseEvent &e){return e.name=="turn_done"&&turn==sget(e.data.get(),"turn_id");},30);
        CHECK(at_done>=0);
        std::lock_guard lock(events.mutex);
        if(strcmp(sget(events.events[static_cast<size_t>(at_done)].data.get(),"status"),status))
            fprintf(stderr,"turn %s ended %s: %s\n",turn.c_str(),sget(events.events[static_cast<size_t>(at_done)].data.get(),"status"),sget(events.events[static_cast<size_t>(at_done)].data.get(),"error"));
        CHECK(!strcmp(sget(events.events[static_cast<size_t>(at_done)].data.get(),"status"),status));
        return at_done;
    };
    auto prompt=[&](const std::string &body)->std::string{
        JsonPtr accepted=json_of(http("POST","/api/sessions/"+sid+"/prompt",body,code));
        CHECK(code==202&&history_valid_id(sget(accepted.get(),"turn_id")));
        return sget(accepted.get(),"turn_id");
    };
    auto message_text=[&](size_t from){
        std::lock_guard lock(events.mutex);
        std::string text;
        for(size_t i=from;i<events.events.size();i++)
            if(is_update(events.events[i],"agent_message_chunk"))text+=sget(get(get(events.events[i].data.get(),"update"),"content"),"text");
        return text;
    };

    // 1. An edit approved with "always allow" switches the session to edit mode.
    size_t mark=events.size();
    const std::string t1=prompt(R"({"prompt":"EDIT_FLOW please"})");
    int found_at=events.wait([](const SseEvent &e){return e.name=="permission_request";},20,mark);
    CHECK(found_at>=0);
    std::string rid;
    {
        std::lock_guard lock(events.mutex);
        J *req=events.events[static_cast<size_t>(found_at)].data.get();
        rid=sget(req,"request_id");
        CHECK(alen(get(req,"options"))==3&&!strcmp(sget(at(get(req,"options"),1),"optionId"),"allow_always"));
        CHECK(!strcmp(sget(req,"risk"),"edit")&&!strcmp(sget(req,"kind"),"edit")&&!strcmp(sget(req,"tool"),"write_file"));
        CHECK(*sget(req,"tool_call_id")&&strstr(sget(req,"preview"),"v2.txt"));
        CHECK(!strstr(sget(req,"preview"),"\033["));
    }
    {
        JsonPtr snap=json_of(http("GET","/api/sessions/"+sid,"",code));
        CHECK(code==200&&!strcmp(sget(get(snap.get(),"pending_approval"),"request_id"),rid.c_str()));
    }
    http("POST","/api/sessions/"+sid+"/approve",R"({"request_id":")"+rid+R"(","option":"allow_always"})",code);
    CHECK(code==200);
    wait_done(t1);
    {
        std::lock_guard lock(events.mutex);
        bool user=false,call=false,diff=false,mode=false,meta=false;
        std::uint64_t last_id=0;
        bool increasing=true;
        for(size_t i=mark;i<events.events.size();i++){
            const SseEvent &e=events.events[i];
            if(e.id<=last_id)increasing=false;
            last_id=e.id;
            J *d=e.data.get(),*u=get(d,"update");
            if(e.name=="user_message")user=t1==sget(d,"turn_id")&&!strcmp(sget(d,"text"),"EDIT_FLOW please");
            if(is_update(e,"tool_call"))call=!strcmp(sget(u,"kind"),"edit")&&!strcmp(sget(u,"title"),"Write v2.txt");
            if(is_update(e,"tool_call_update")){
                J *c=at(get(u,"content"),0);
                diff=!strcmp(sget(c,"type"),"diff")&&!strcmp(sget(c,"newText"),"alpha\n")&&get(c,"oldText")==nullptr
                    &&json_object_get_int(get(get(u,"_meta"),"added"))==1&&json_object_get_int(get(get(u,"_meta"),"removed"))==0
                    &&get(get(u,"_meta"),"duration_ms");
            }
            if(is_update(e,"current_mode_update"))mode=!strcmp(sget(u,"currentModeId"),"edit");
            if(e.name=="session_meta"&&bget(d,"saved"))meta=!strcmp(sget(d,"title"),"EDIT_FLOW please")&&cid==sget(d,"conversation_id")&&!strcmp(sget(d,"mode"),"edit");
        }
        CHECK(user&&call&&diff&&mode&&meta&&increasing);
    }
    CHECK(message_text(mark).find("EDIT_DONE")!=std::string::npos);
    {
        char *bytes=read_bytes((std::string(a.root)+"/v2.txt").c_str(),64,nullptr);
        CHECK(bytes&&!strcmp(bytes,"alpha\n"));free(bytes);
        JsonPtr meta(history_meta(a,cid));
        CHECK(meta&&!strcmp(sget(meta.get(),"title"),"EDIT_FLOW please")&&!strcmp(sget(meta.get(),"approval_mode"),"edit"));
    }
    {
        JsonPtr changes=json_of(http("GET","/api/sessions/"+sid+"/changes","",code));
        J *file=at(get(changes.get(),"files"),0);
        CHECK(code==200&&alen(get(changes.get(),"files"))==1&&!strcmp(sget(file,"path"),"v2.txt")&&!strcmp(sget(file,"status"),"added"));
        CHECK(json_object_get_int(get(file,"added"))==1&&json_object_get_int(get(file,"removed"))==0);
        JsonPtr one=json_of(http("GET","/api/sessions/"+sid+"/changes?path=v2.txt","",code));
        CHECK(code==200&&strstr(sget(at(get(one.get(),"files"),0),"diff"),"+alpha"));
        http("GET","/api/sessions/"+sid+"/changes?path=other.txt","",code);
        CHECK(code==404);
    }

    // 2. A refusal with a reason reaches the model and the turn goes on.
    mark=events.size();
    const std::string t2=prompt(R"({"prompt":"DENY_FLOW now"})");
    found_at=events.wait([](const SseEvent &e){return e.name=="permission_request";},20,mark);
    CHECK(found_at>=0);
    {
        std::lock_guard lock(events.mutex);
        J *req=events.events[static_cast<size_t>(found_at)].data.get();
        rid=sget(req,"request_id");
        CHECK(!strcmp(sget(req,"risk"),"execute")&&strstr(sget(at(get(req,"options"),1),"name"),"commands"));
    }
    http("POST","/api/sessions/"+sid+"/approve",R"({"request_id":")"+rid+R"(","option":"reject","feedback":"use printf instead"})",code);
    CHECK(code==200);
    wait_done(t2);
    CHECK(message_text(mark).find("ADJUSTED")!=std::string::npos);
    CHECK(model_saw("use printf instead"));
    CHECK(access((std::string(a.root)+"/denied.txt").c_str(),F_OK)!=0);
    {
        std::lock_guard lock(events.mutex);
        bool resolved=false;
        for(size_t i=mark;i<events.events.size();i++)
            if(events.events[i].name=="permission_resolved")resolved=!strcmp(sget(events.events[i].data.get(),"option"),"reject");
        CHECK(resolved);
    }

    // 3. Reasoning streams as thought chunks; the id marks a replay point.
    mark=events.size();
    const std::string t3=prompt(R"({"prompt":"THINK_FLOW"})");
    wait_done(t3);
    std::uint64_t replay_from=0;
    {
        std::lock_guard lock(events.mutex);
        bool thought=false;
        for(size_t i=mark;i<events.events.size();i++){
            if(events.events[i].name=="user_message"&&t3==sget(events.events[i].data.get(),"turn_id"))replay_from=events.events[i].id;
            if(is_update(events.events[i],"agent_thought_chunk"))thought=!strcmp(sget(get(get(events.events[i].data.get(),"update"),"content"),"text"),"pondering deeply");
        }
        CHECK(thought&&replay_from>0);
    }

    // 4. Subagents report their progress.
    mark=events.size();
    const std::string t4=prompt(R"({"prompt":"SUB_FLOW"})");
    wait_done(t4);
    {
        std::lock_guard lock(events.mutex);
        bool started=false,completed=false;
        for(size_t i=mark;i<events.events.size();i++){
            if(events.events[i].name!="subagent")continue;
            J *d=events.events[i].data.get();
            if(!strcmp(sget(d,"status"),"started"))started=!strcmp(sget(d,"agent"),"research")&&!strcmp(sget(d,"prompt"),"look around");
            if(!strcmp(sget(d,"status"),"completed"))completed=strstr(sget(d,"summary"),"SUB_FINDINGS")!=nullptr;
        }
        CHECK(started&&completed);
    }
    CHECK(message_text(mark).find("SUB_DONE")!=std::string::npos);

    // 5. Attachments: an image and a workspace file.
    mark=events.size();
    {
        JsonPtr body(obj());
        put(body.get(),"prompt",str("ATTACH_FLOW"));
        J *list=arr(),*image=obj(),*file=obj();
        char encoded[256]{};
        EVP_EncodeBlock(reinterpret_cast<unsigned char *>(encoded),tiny_png,sizeof tiny_png);
        put(image,"type",str("image"));put(image,"data",str(encoded));put(image,"name",str("pixel.png"));
        put(file,"type",str("file"));put(file,"path",str("v2.txt"));
        add(list,image);add(list,file);
        put(body.get(),"attachments",list);
        const std::string t5=prompt(json_object_to_json_string_ext(body.get(),JSON_C_TO_STRING_PLAIN));
        wait_done(t5);
        CHECK(message_text(mark).find("SAW_IMAGE")!=std::string::npos);
        http("POST","/api/sessions/"+sid+"/prompt",R"({"prompt":"x","attachments":[{"type":"image","data":"bm90IGFuIGltYWdl"}]})",code);
        CHECK(code==400);
    }

    // 6. Commands that need an idle session answer 409 while a turn runs.
    mark=events.size();
    const std::string t6=prompt(R"({"prompt":"SLOW_FLOW","mode":"full"})");
    CHECK(events.wait([](const SseEvent &e){return is_update(e,"tool_call")&&!strcmp(sget(get(e.data.get(),"update"),"kind"),"execute");},20,mark)>=0);
    http("POST","/api/sessions/"+sid+"/rewind",R"({"turn_id":")"+t1+R"("})",code);
    CHECK(code==409);
    http("POST","/api/sessions/"+sid+"/compact","{}",code);
    CHECK(code==409);
    http("POST","/api/sessions/"+sid+"/model",R"({"profile":"serve-v2"})",code);
    CHECK(code==409);
    {
        JsonPtr listed=json_of(http("GET","/api/sessions","",code));
        bool running=false;
        for(size_t i=0;i<alen(get(listed.get(),"sessions"));i++){
            J *s=at(get(listed.get(),"sessions"),i);
            if(sid==sget(s,"id"))running=bget(s,"running")&&cid==sget(s,"conversation_id")&&!strcmp(sget(s,"title"),"EDIT_FLOW please");
        }
        CHECK(running);
    }
    wait_done(t6);

    // 7. A client that reconnects with Last-Event-ID gets what it missed;
    // one too far behind (or ahead) gets a snapshot.
    {
        SseCollector replay;
        replay.start(base+"/api/sessions/"+sid+"/events",token,std::to_string(replay_from));
        CHECK(replay.wait([](const SseEvent &e){return is_update(e,"agent_thought_chunk");})>=0);
        std::lock_guard lock(replay.mutex);
        CHECK(replay.events[0].name!="snapshot"&&replay.events[0].id==replay_from+1);
    }
    {
        SseCollector fresh_client;
        fresh_client.start(base+"/api/sessions/"+sid+"/events",token,"999999999");
        CHECK(fresh_client.wait([](const SseEvent &){return true;})==0);
        std::lock_guard lock(fresh_client.mutex);
        CHECK(fresh_client.events[0].name=="snapshot"&&alen(get(fresh_client.events[0].data.get(),"transcript"))>0);
    }

    // 8. Listings and read-only endpoints carry no secrets.
    {
        JsonPtr history=json_of(http("GET","/api/history?workspace="+std::string(a.root),"",code));
        J *entry=nullptr;
        for(size_t i=0;i<alen(get(history.get(),"conversations"));i++)
            if(cid==sget(at(get(history.get(),"conversations"),i),"id"))entry=at(get(history.get(),"conversations"),i);
        CHECK(code==200&&entry&&!strcmp(sget(entry,"session_id"),sid.c_str()));
        JsonPtr spaces=json_of(http("GET","/api/workspaces","",code));
        bool found=false;
        for(size_t i=0;i<alen(get(spaces.get(),"workspaces"));i++){
            J *w=at(get(spaces.get(),"workspaces"),i);
            if(!strcmp(sget(w,"workspace"),a.root))found=json_object_get_int(get(w,"conversations"))==1&&bget(w,"default");
        }
        CHECK(found);
        // Searched with slashes unescaped, so "/bin/false" cannot hide as "\/bin\/false".
        auto plain=[&](const std::string &text){
            JsonPtr doc(json_tokener_parse(text.c_str()));
            CHECK(doc);
            return std::string(json_object_to_json_string_ext(doc.get(),JSON_C_TO_STRING_PLAIN|JSON_C_TO_STRING_NOSLASHESCAPE));
        };
        const std::string providers=plain(http("GET","/api/config/providers","",code));
        CHECK(code==200&&providers.find("\"serve-v2\"")!=std::string::npos&&providers.find("fake-test-key")==std::string::npos);
        CHECK(providers.find("\"host\":\""+model_host+"\"")!=std::string::npos);
        CHECK(providers.find("\"base_url\":\""+model_host+"/v1\"")!=std::string::npos&&providers.find("\"has_key\":true")!=std::string::npos);
        // Model setup without a terminal (DeskCode Desktop).
        {
            JsonPtr presets=json_of(http("GET","/api/config/presets","",code));
            CHECK(code==200&&alen(get(presets.get(),"presets"))==9);
            bool ollama=false,generic=false;
            for(size_t i=0;i<alen(get(presets.get(),"presets"));i++){
                J *p=at(get(presets.get(),"presets"),i);
                if(!strcmp(sget(p,"id"),"ollama"))ollama=!bget(p,"needs_key")&&!strcmp(sget(p,"label"),"Ollama (local)");
                if(!strcmp(sget(p,"id"),"anthropic"))generic=!strcmp(sget(p,"protocol"),"anthropic")&&bget(p,"needs_key");
            }
            CHECK(ollama&&generic);
            const std::string settings_path=std::string(a.config_dir)+"/settings.json";
            auto settings=[&]{return JsonPtr(json_object_from_file(settings_path.c_str()));};
            const std::string same_url=model_host+"/v1";
            const std::string other_url="http://localhost:"+model_host.substr(model_host.rfind(':')+1)+"/v1";
            // The provider's list, with the saved key for the server it was saved for...
            JsonPtr listed=json_of(http("POST","/api/config/models",R"({"protocol":"openai","base_url":")"+same_url+R"(","profile":"serve-v2"})",code));
            CHECK(code==200&&!strcmp(sget(at(get(listed.get(),"models"),0),"id"),"listed-model"));
            CHECK(json_object_get_int(get(at(get(listed.get(),"models"),0),"reported_context_window"))==131072);
            // ...but not for another server: without a key nothing is sent.
            http("POST","/api/config/models",R"({"protocol":"openai","base_url":")"+other_url+R"(","profile":"serve-v2"})",code);
            CHECK(code==502);
            http("POST","/api/config/models",R"({"protocol":"openai","base_url":")"+other_url+R"(","api_key":"typed-key"})",code);
            CHECK(code==200);
            {
                std::lock_guard lock(bodies_mutex);
                CHECK(list_auth.size()==2&&list_auth[0].find("fake-test-key")!=std::string::npos&&list_auth[1].find("typed-key")!=std::string::npos);
            }
            http("POST","/api/config/models",R"({"protocol":"other","base_url":")"+same_url+R"("})",code);
            CHECK(code==400);
            // Add: the URL is normalized, the key trimmed and never echoed.
            const std::string added=plain(http("POST","/api/config/providers",R"({"profile":"gui-added","protocol":"openai","base_url":")"+same_url+
                R"(/chat/completions/","model":"listed-model","api_key":"  gui-secret-key \n","reported_context_window":131072})",code));
            CHECK(code==200&&added.find("gui-secret-key")==std::string::npos&&added.find("\"base_url\":\""+same_url+"\"")!=std::string::npos);
            {
                JsonPtr saved=settings();
                J *entry=get(get(saved.get(),"profiles"),"gui-added");
                CHECK(!strcmp(sget(entry,"api_key"),"gui-secret-key")&&iget(entry,"reported_context_window",0)==131072);
                CHECK(!strcmp(sget(saved.get(),"active_profile"),"serve-v2"));
                struct stat st{};CHECK(!stat(settings_path.c_str(),&st)&&(st.st_mode&0777)==0600);
            }
            http("POST","/api/config/providers",R"({"profile":"gui-added","protocol":"openai","base_url":")"+same_url+R"(","model":"m","api_key":"k"})",code);
            CHECK(code==409);
            // Edit without a key keeps it; a new model forgets the old window.
            http("POST","/api/config/providers",R"({"original":"gui-added","profile":"gui-added","protocol":"openai","base_url":")"+same_url+R"(","model":"other-model"})",code);
            CHECK(code==200);
            {
                JsonPtr saved=settings();
                J *entry=get(get(saved.get(),"profiles"),"gui-added");
                CHECK(!strcmp(sget(entry,"api_key"),"gui-secret-key")&&!strcmp(sget(entry,"model"),"other-model")&&!get(entry,"reported_context_window"));
            }
            // The key does not follow the configuration to another server.
            const std::string moved=http("POST","/api/config/providers",R"({"original":"gui-added","profile":"gui-added","protocol":"openai","base_url":")"+other_url+R"(","model":"other-model"})",code);
            CHECK(code==400&&moved.find("enter the API key again")!=std::string::npos);
            // Rename and make it the default, then back.
            http("POST","/api/config/providers",R"({"original":"gui-added","profile":"gui-renamed","protocol":"openai","base_url":")"+same_url+R"(","model":"other-model","make_active":true})",code);
            CHECK(code==200);
            {
                JsonPtr saved=settings();
                CHECK(!get(get(saved.get(),"profiles"),"gui-added")&&!strcmp(sget(get(get(saved.get(),"profiles"),"gui-renamed"),"api_key"),"gui-secret-key"));
                CHECK(!strcmp(sget(saved.get(),"active_profile"),"gui-renamed"));
            }
            // A session started without a model uses the one set as default
            // now, not the one serve started with.
            {
                JsonPtr made=json_of(http("POST","/api/sessions","{}",code));
                CHECK(code==201&&!strcmp(sget(get(made.get(),"session"),"profile"),"gui-renamed"));
                http("DELETE","/api/sessions/"+std::string(sget(get(made.get(),"session"),"id")),"",code);
                CHECK(code==200);
            }
            JsonPtr active=json_of(http("POST","/api/config/active",R"({"profile":"serve-v2"})",code));
            CHECK(code==200&&!strcmp(sget(active.get(),"active"),"serve-v2"));
            http("POST","/api/config/active",R"({"profile":"missing"})",code);
            CHECK(code==404);
            // A preset that needs no key; incomplete entries are refused.
            http("POST","/api/config/providers",R"({"profile":"local-llm","preset":"ollama","protocol":"openai","base_url":"http://127.0.0.1:11434/v1","model":"llama3"})",code);
            CHECK(code==200);
            CHECK(!strcmp(sget(get(get(settings().get(),"profiles"),"local-llm"),"api_key"),"ollama"));
            http("POST","/api/config/providers",R"({"profile":"no-model","protocol":"openai","base_url":")"+same_url+R"(","model":"","api_key":"k"})",code);
            CHECK(code==400);
            http("POST","/api/config/providers",R"({"profile":"bad name","protocol":"openai","base_url":")"+same_url+R"(","model":"m","api_key":"k"})",code);
            CHECK(code==400);
            for(const char *name:{"gui-renamed","local-llm"}){
                http("DELETE",std::string("/api/config/providers/")+name,"",code);
                CHECK(code==200);
            }
            http("DELETE","/api/config/providers/gui-renamed","",code);
            CHECK(code==404);
            JsonPtr after=settings();
            CHECK(json_object_object_length(get(after.get(),"profiles"))==1&&!strcmp(sget(after.get(),"active_profile"),"serve-v2"));
        }
        const std::string mcp=plain(http("GET","/api/mcp/status?session="+sid,"",code));
        CHECK(code==200&&mcp.find("\"local\"")!=std::string::npos&&mcp.find("\"disabled\"")!=std::string::npos);
        CHECK(mcp.find("https://mcp.example.com\"")!=std::string::npos);
        for(const char *secret:{"mcp-env-secret","mcp-header-secret","urlquerysecret","/path","secret-arg-value","/bin/false"})
            CHECK(mcp.find(secret)==std::string::npos);
        const std::string commands=plain(http("GET","/api/commands?session="+sid,"",code));
        CHECK(code==200&&commands.find("\"compact\"")!=std::string::npos);
        JsonPtr files=json_of(http("GET","/api/sessions/"+sid+"/files?q=v2","",code));
        CHECK(code==200&&alen(get(files.get(),"files"))==1&&!strcmp(json_object_get_string(at(get(files.get(),"files"),0)),"v2.txt"));
        JsonPtr git=json_of(http("GET","/api/sessions/"+sid+"/git","",code));
        CHECK(code==200&&!bget(git.get(),"available"));
    }
    // Git panel: changes of a repository, and none from one whose config
    // would run programs.
    {
        const std::string repo=std::string(a.root)+"/repo";
        CHECK(!mkdirs(repo.c_str(),0700));
        const std::string setup="cd '"+repo+"' && git init -q && printf 'one\\ntwo\\n' > tracked.txt && git add tracked.txt && "
            "git -c user.email=t@example.com -c user.name=t commit -qm init && printf 'one\\nTWO\\nthree\\n' > tracked.txt && printf 'n\\n' > fresh.txt";
        CHECK(system(setup.c_str())==0);
        JsonPtr made=json_of(http("POST","/api/sessions",R"({"cwd":")"+repo+R"("})",code));
        CHECK(code==201);
        const std::string git_sid=sget(get(made.get(),"session"),"id");
        JsonPtr git=json_of(http("GET","/api/sessions/"+git_sid+"/git","",code));
        CHECK(code==200&&bget(git.get(),"available"));
        bool tracked=false,untracked=false;
        for(size_t i=0;i<alen(get(git.get(),"files"));i++){
            J *f=at(get(git.get(),"files"),i);
            if(!strcmp(sget(f,"path"),"tracked.txt"))tracked=!strcmp(sget(f,"worktree"),"M")&&json_object_get_int(get(f,"added"))==2&&json_object_get_int(get(f,"removed"))==1;
            if(!strcmp(sget(f,"path"),"fresh.txt"))untracked=!strcmp(sget(f,"index"),"?");
        }
        CHECK(tracked&&untracked);
        JsonPtr diff=json_of(http("GET","/api/sessions/"+git_sid+"/git?path=tracked.txt","",code));
        CHECK(strstr(sget(diff.get(),"diff"),"+TWO")&&strstr(sget(diff.get(),"diff"),"-two"));
        JsonPtr fresh_diff=json_of(http("GET","/api/sessions/"+git_sid+"/git?path=fresh.txt","",code));
        CHECK(strstr(sget(fresh_diff.get(),"diff"),"+n"));
        http("GET","/api/sessions/"+git_sid+"/git?path=../escape","",code);
        CHECK(code==200);
        // A workspace below the repository root: paths stay relative to the root.
        {
            const std::string sub_setup="cd '"+repo+"' && mkdir -p 'sub dir' && printf 'a\\n' > 'sub dir/in[1].txt' && git add 'sub dir' && "
                "git -c user.email=t@example.com -c user.name=t commit -qm sub && printf 'b\\n' > 'sub dir/in[1].txt' && printf 'z\\n' > 'sub dir/new.txt'";
            CHECK(system(sub_setup.c_str())==0);
            JsonPtr sub_made=json_of(http("POST","/api/sessions",R"({"cwd":")"+repo+R"(/sub dir"})",code));
            CHECK(code==201);
            const std::string sub_sid=sget(get(sub_made.get(),"session"),"id");
            JsonPtr sub_git=json_of(http("GET","/api/sessions/"+sub_sid+"/git","",code));
            bool listed=false;
            for(size_t i=0;i<alen(get(sub_git.get(),"files"));i++)listed|=!strcmp(sget(at(get(sub_git.get(),"files"),i),"path"),"sub dir/in[1].txt");
            CHECK(listed);
            JsonPtr sub_diff=json_of(http("GET","/api/sessions/"+sub_sid+"/git?path=sub%20dir/in%5B1%5D.txt","",code));
            CHECK(code==200&&strstr(sget(sub_diff.get(),"diff"),"+b")&&strstr(sget(sub_diff.get(),"diff"),"-a"));
            JsonPtr sub_new=json_of(http("GET","/api/sessions/"+sub_sid+"/git?path=sub%20dir/new.txt","",code));
            CHECK(strstr(sget(sub_new.get(),"diff"),"+z"));
            http("DELETE","/api/sessions/"+sub_sid,"",code);
            CHECK(code==200);
        }
        CHECK(system(("cd '"+repo+"' && git config core.fsmonitor ./monitor.sh").c_str())==0);
        JsonPtr refused=json_of(http("GET","/api/sessions/"+git_sid+"/git","",code));
        CHECK(!bget(refused.get(),"available")&&*sget(refused.get(),"reason"));
        http("DELETE","/api/sessions/"+git_sid,"",code);
        CHECK(code==200);
    }
    // Rename.
    http("PATCH","/api/sessions/"+sid,R"({"title":"Renamed v2"})",code);
    CHECK(code==200);
    {JsonPtr meta(history_meta(a,cid));CHECK(!strcmp(sget(meta.get(),"title"),"Renamed v2"));}

    // 9. Rewind restores files and cuts the conversation; the request comes back.
    {
        JsonPtr rewound=json_of(http("POST","/api/sessions/"+sid+"/rewind",R"({"turn_id":")"+t1+R"(","files":true})",code));
        CHECK(code==200&&!strcmp(sget(rewound.get(),"prompt"),"EDIT_FLOW please"));
        CHECK(json_object_get_int(get(rewound.get(),"removed_turns"))==6);
        CHECK(access((std::string(a.root)+"/v2.txt").c_str(),F_OK)!=0);
        JsonPtr snap=json_of(http("GET","/api/sessions/"+sid,"",code));
        CHECK(alen(get(snap.get(),"transcript"))==0);
        JsonPtr record(history_read(a,cid));
        CHECK(alen(get(record.get(),"context"))==0&&alen(get(record.get(),"transcript"))==0);
        JsonPtr changes=json_of(http("GET","/api/sessions/"+sid+"/changes","",code));
        CHECK(alen(get(changes.get(),"files"))==0);
    }
    // 10. Compaction keeps the conversation going from a summary.
    mark=events.size();
    wait_done(prompt(R"({"prompt":"after rewind"})"));
    {
        JsonPtr compacted=json_of(http("POST","/api/sessions/"+sid+"/compact","{}",code));
        CHECK(code==200&&!strcmp(sget(compacted.get(),"summary"),"SUMMARY_OF_WORK"));
        CHECK(events.wait([](const SseEvent &e){return e.name=="context_compacted";},10,mark)>=0);
        JsonPtr record(history_read(a,cid));
        CHECK(strstr(json_object_to_json_string(get(record.get(),"context")),"SUMMARY_OF_WORK"));
        JsonPtr switched=json_of(http("POST","/api/sessions/"+sid+"/model",R"({"profile":"no-such-profile"})",code));
        CHECK(code==404);
        // Another model takes the conversation over as it is.
        http("POST","/api/config/providers",R"({"profile":"serve-v2-b","protocol":"openai","base_url":")"+model_host+R"(/v1","model":"model-b","api_key":"key-b"})",code);
        CHECK(code==200);
        JsonPtr moved=json_of(http("POST","/api/sessions/"+sid+"/model",R"({"profile":"serve-v2-b"})",code));
        CHECK(code==200&&!strcmp(sget(moved.get(),"model"),"model-b")&&!bget(moved.get(),"context_reset"));
        wait_done(prompt(R"({"prompt":"AFTER_SWITCH"})"));
        CHECK(model_saw("AFTER_SWITCH"));
        {
            std::lock_guard lock(bodies_mutex);
            const auto last=std::find_if(bodies.rbegin(),bodies.rend(),[](const std::string &b){return b.find("AFTER_SWITCH")!=std::string::npos;});
            CHECK(last!=bodies.rend()&&last->find("SUMMARY_OF_WORK")!=std::string::npos&&last->find("\"model\":\"model-b\"")!=std::string::npos);
        }
        JsonPtr after(history_read(a,cid));
        CHECK(!strcmp(sget(after.get(),"profile"),"serve-v2-b")&&strstr(json_object_to_json_string(get(after.get(),"context")),"AFTER_SWITCH"));
    }
    // 15. Members: other AIs join the conversation.
    {
        for(const char *profile:{"member-read","member-chat"}){
            const std::string model=!strcmp(profile,"member-read")?"member-model":"member-chat";
            http("POST","/api/config/providers",R"({"profile":")"+std::string(profile)+R"(","protocol":"openai","base_url":")"+model_host+R"(/v1","model":")"+model+R"(","api_key":"member-key"})",code);
            CHECK(code==200);
        }
        JsonPtr reviewer=json_of(http("POST","/api/sessions/"+sid+"/members",R"({"name":"Reviewer","profile":"member-read","permission":"read","persona":"Checks the code"})",code));
        CHECK(code==201&&bget(get(reviewer.get(),"member"),"join"));
        const std::string reviewer_id=sget(get(reviewer.get(),"member"),"id");
        JsonPtr tester=json_of(http("POST","/api/sessions/"+sid+"/members",R"({"name":"Tester","profile":"member-chat","permission":"chat","join":false})",code));
        CHECK(code==201);
        const std::string tester_id=sget(get(tester.get(),"member"),"id");
        http("POST","/api/sessions/"+sid+"/members",R"({"name":"bad name","profile":"member-chat"})",code);
        CHECK(code==400);
        http("POST","/api/sessions/"+sid+"/members",R"({"name":"reviewer","profile":"member-chat"})",code);
        CHECK(code==409);
        http("POST","/api/sessions/"+sid+"/members",R"({"name":"Other","profile":"no-such"})",code);
        CHECK(code==400);
        http("POST","/api/sessions/"+sid+"/members",R"({"name":"deskcode","profile":"member-chat"})",code);
        CHECK(code==400);
        http("POST","/api/sessions/"+sid+"/members",R"({"name":"Other","profile":"member-chat","permission":"admin"})",code);
        CHECK(code==400);
        auto bodies_for=[&](const std::string &model,const std::string &needle){
            std::vector<std::string> found;
            std::lock_guard lock(bodies_mutex);
            for(const auto &b:bodies)
                if(b.find("\"model\":\""+model+"\"")!=std::string::npos&&b.find(needle)!=std::string::npos)found.push_back(b);
            return found;
        };
        auto member_said=[&](size_t from,const std::string &id){
            std::lock_guard lock(events.mutex);
            std::string text;
            for(size_t i=from;i<events.events.size();i++){
                if(!is_update(events.events[i],"agent_message_chunk"))continue;
                J *update=get(events.events[i].data.get(),"update");
                if(id==sget(get(update,"_meta"),"author"))text+=sget(get(update,"content"),"text");
            }
            return text;
        };
        // The member that joined the discussion speaks after DeskCode; the other stays quiet.
        mark=events.size();
        wait_done(prompt(R"({"prompt":"MEMBERS_ONE"})"));
        CHECK(member_said(mark,reviewer_id)=="REVIEWER_SAYS");
        CHECK(member_said(mark,tester_id).empty());
        CHECK(events.wait([&](const SseEvent &e){return e.name=="member_turn"&&reviewer_id==sget(e.data.get(),"member_id")&&!strcmp(sget(e.data.get(),"status"),"done");},5,mark)>=0);
        {
            const auto seen=bodies_for("member-model","MEMBERS_ONE");
            CHECK(seen.size()==1);
            if(!seen.empty()){
                JsonPtr request(json_tokener_parse(seen[0].c_str()));
                // It reads the conversation with every author named, and gets read-only tools only.
                const std::string all=json_object_to_json_string_ext(get(request.get(),"messages"),JSON_C_TO_STRING_PLAIN);
                CHECK((all.find("[User] MEMBERS_ONE")!=std::string::npos||all.find("[用户] MEMBERS_ONE")!=std::string::npos)
                      &&all.find("[DeskCode]")!=std::string::npos&&all.find("Checks the code")!=std::string::npos);
                // The instructions arrive as the system prompt, never summarized away.
                CHECK(!strcmp(sget(at(get(request.get(),"messages"),0),"role"),"system")&&all.find("Carry forward")==std::string::npos);
                J *tools=get(request.get(),"tools");
                CHECK(alen(tools)>=3);
                for(size_t i=0;i<alen(tools);i++){
                    const std::string name=sget(get(at(tools,i),"function"),"name");
                    CHECK(name=="list_files"||name=="search_text"||name=="read_file"||name=="code_outline"||name=="lsp");
                }
            }
        }
        CHECK(bodies_for("member-chat","MEMBERS_ONE").empty());
        // DeskCode sees what the member said.
        wait_done(prompt(R"({"prompt":"MEMBERS_TWO"})"));
        {
            const auto main=bodies_for("model-b","MEMBERS_TWO");
            CHECK(!main.empty()&&main.front().find("REVIEWER_SAYS")!=std::string::npos);
            if(!main.empty()){
                // The note and the next request reach the model as one user message.
                JsonPtr request(json_tokener_parse(main.front().c_str()));
                J *messages=get(request.get(),"messages");
                const size_t n=alen(messages);
                CHECK(n>=2&&!strcmp(sget(at(messages,n-1),"role"),"user")&&!strcmp(sget(at(messages,n-2),"role"),"assistant"));
                const std::string last=json_object_to_json_string_ext(at(messages,n-1),JSON_C_TO_STRING_PLAIN);
                CHECK(last.find("REVIEWER_SAYS")!=std::string::npos&&last.find("MEMBERS_TWO")!=std::string::npos&&last.find("_member")==std::string::npos);
            }
        }
        // Naming a member asks only it; a reply naming another brings that one in once.
        mark=events.size();
        wait_done(prompt(R"({"prompt":"@Tester ASK_TESTER please"})"));
        CHECK(bodies_for("model-b","ASK_TESTER").empty());
        {
            const auto asked=bodies_for("member-chat","ASK_TESTER");
            CHECK(asked.size()==1&&asked.front().find("\"tools\"")==std::string::npos);
        }
        CHECK(member_said(mark,tester_id)=="TESTER_SAYS @Reviewer");
        CHECK(member_said(mark,reviewer_id)=="REVIEWER_SAYS");
        CHECK(!bodies_for("member-model","Tester named you").empty()||!bodies_for("member-model","Tester 在发言中点名了你").empty());
        // A read-only member cannot write.
        mark=events.size();
        wait_done(prompt(R"({"prompt":"@Reviewer WRITE_ATTEMPT now"})"));
        CHECK(member_said(mark,reviewer_id)=="REVIEWER_BLOCKED");
        CHECK(access((std::string(a.root)+"/member.txt").c_str(),F_OK)!=0);
        auto authored_tool=[&](const std::string &id){
            return [id](const SseEvent &e){return is_update(e,"tool_call")&&id==sget(get(get(e.data.get(),"update"),"_meta"),"author");};
        };
        CHECK(events.wait(authored_tool(reviewer_id),5,mark)>=0);
        // Without the switch a member stays quiet unless named, even when it
        // is turned off while DeskCode is still working.
        mark=events.size();
        const std::string quiet=prompt(R"({"prompt":"SLOW_FLOW MEMBERS_QUIET"})");
        CHECK(events.wait([](const SseEvent &e){return is_update(e,"tool_call")&&!strcmp(sget(get(e.data.get(),"update"),"kind"),"execute");},20,mark)>=0);
        http("PATCH","/api/sessions/"+sid+"/members/"+reviewer_id,R"({"join":false})",code);
        CHECK(code==200);
        wait_done(quiet);
        CHECK(bodies_for("member-model","MEMBERS_QUIET").empty());
        // Members stay with the saved conversation, their words in its record.
        {
            JsonPtr record(history_read(a,cid));
            CHECK(alen(get(record.get(),"members"))==2);
            const std::string transcript=json_object_to_json_string_ext(get(record.get(),"transcript"),JSON_C_TO_STRING_PLAIN);
            CHECK(transcript.find("\"_member\":\""+reviewer_id+"\"")!=std::string::npos);
            JsonPtr snap=json_of(http("GET","/api/sessions/"+sid,"",code));
            bool attributed=false;
            for(size_t i=0;i<alen(get(snap.get(),"transcript"));i++){
                J *entry=at(get(snap.get(),"transcript"),i);
                if(reviewer_id==sget(entry,"author")&&!strcmp(sget(entry,"text"),"REVIEWER_SAYS"))attributed=true;
            }
            CHECK(attributed);
            J *members=get(snap.get(),"members");
            CHECK(alen(members)==2&&!bget(at(members,0),"join")&&json_object_get_int64(get(get(at(members,0),"usage"),"total"))>0);
            CHECK(std::string(json_object_to_json_string(snap.get())).find("member-key")==std::string::npos);
        }
        // Skipping takes a member out of the queue, or stops the one speaking.
        auto speaking=[&](const std::string &id){
            return [id](const SseEvent &e){return e.name=="session_meta"&&id==sget(get(e.data.get(),"round"),"speaker");};
        };
        mark=events.size();
        const std::string slow=prompt(R"({"prompt":"@Reviewer @Tester SLOW_MEMBER"})");
        CHECK(events.wait(speaking(reviewer_id),10,mark)>=0);
        http("POST","/api/sessions/"+sid+"/members/"+tester_id+"/skip","{}",code);
        CHECK(code==200);
        http("POST","/api/sessions/"+sid+"/members/"+reviewer_id+"/skip","{}",code);
        CHECK(code==200);
        wait_done(slow);
        CHECK(events.wait([&](const SseEvent &e){return e.name=="member_turn"&&reviewer_id==sget(e.data.get(),"member_id")&&!strcmp(sget(e.data.get(),"status"),"skipped");},5,mark)>=0);
        CHECK(member_said(mark,reviewer_id).empty()&&bodies_for("member-chat","SLOW_MEMBER").empty());
        http("POST","/api/sessions/"+sid+"/members/"+tester_id+"/skip","{}",code);
        CHECK(code==409);
        // Stopping while a member speaks ends the turn as stopped.
        mark=events.size();
        const std::string stopped=prompt(R"({"prompt":"@Reviewer SLOW_MEMBER again"})");
        CHECK(events.wait(speaking(reviewer_id),10,mark)>=0);
        http("POST","/api/sessions/"+sid+"/cancel","{}",code);
        CHECK(code==200);
        wait_done(stopped,"cancelled");
        // A member that may change code edits the workspace within the turn,
        // so the turn's changes list its edit and rewinding undoes it.
        JsonPtr builder=json_of(http("POST","/api/sessions/"+sid+"/members",R"({"name":"Builder","profile":"member-read","permission":"write","join":false})",code));
        CHECK(code==201);
        const std::string builder_id=sget(get(builder.get(),"member"),"id");
        const std::string built_path=std::string(a.root)+"/member-built.txt";
        mark=events.size();
        const std::string built=prompt(R"({"prompt":"@Builder BUILD_IT"})");
        wait_done(built);
        CHECK(member_said(mark,builder_id)=="BUILT"&&access(built_path.c_str(),F_OK)==0);
        CHECK(events.wait(authored_tool(builder_id),5,mark)>=0);
        {
            JsonPtr changes=json_of(http("GET","/api/sessions/"+sid+"/changes","",code));
            bool listed=false;
            for(size_t i=0;i<alen(get(changes.get(),"files"));i++)
                if(!strcmp(sget(at(get(changes.get(),"files"),i),"path"),"member-built.txt"))listed=true;
            CHECK(code==200&&listed);
        }
        http("POST","/api/sessions/"+sid+"/rewind",R"({"turn_id":")"+built+R"(","files":true})",code);
        CHECK(code==200&&access(built_path.c_str(),F_OK)!=0);
        // Its edits wait for approval like DeskCode's, and the request names it.
        http("POST","/api/sessions/"+sid+"/mode",R"({"mode":"ask"})",code);
        CHECK(code==200);
        mark=events.size();
        const std::string approved=prompt(R"({"prompt":"@Builder BUILD_IT"})");
        const int asked_at=events.wait([](const SseEvent &e){return e.name=="permission_request";},20,mark);
        CHECK(asked_at>=0);
        std::string rid;
        {
            std::lock_guard lock(events.mutex);
            J *request=events.events[static_cast<size_t>(asked_at)].data.get();
            CHECK(builder_id==sget(request,"author")&&!strcmp(sget(request,"author_name"),"Builder"));
            rid=sget(request,"request_id");
        }
        http("POST","/api/sessions/"+sid+"/approve",R"({"request_id":")"+rid+R"(","option":"allow"})",code);
        CHECK(code==200);
        wait_done(approved);
        CHECK(access(built_path.c_str(),F_OK)==0);
        http("POST","/api/sessions/"+sid+"/mode",R"({"mode":"full"})",code);
        CHECK(code==200);
        // A discussion: everyone at the table speaks at the same time, then
        // answers the others, and DeskCode concludes. Nobody changes files.
        const auto discuss=[&](const std::string &members){
            return http("POST","/api/sessions/"+sid+"/prompt",R"({"prompt":"DISCUSS_IT now","discuss":{"rounds":2,"members":[)"+members+"]}}",code);
        };
        discuss("\"main\"");
        CHECK(code==400);
        discuss("\"main\",\"nobody\"");
        CHECK(code==400);
        mark=events.size();
        {
            JsonPtr accepted=json_of(discuss("\"main\",\""+reviewer_id+"\",\""+tester_id+"\""));
            CHECK(code==202);
            const std::string turn=sget(accepted.get(),"turn_id");
            wait_done(turn);
            auto of_type=[&](const char *type){
                std::lock_guard lock(events.mutex);
                size_t count=0;
                for(size_t i=mark;i<events.events.size();i++){
                    J *data=events.events[i].data.get();
                    if(events.events[i].name=="discussion"&&!strcmp(sget(data,"type"),type)&&turn==sget(data,"turn_id"))count++;
                }
                return count;
            };
            CHECK(of_type("start")==1&&of_type("round")==2&&of_type("done")==6&&of_type("end")==1);
            CHECK(most_openings>=2);
            // In the second round each reads what the others opened with.
            const auto second=bodies_for("member-chat","DISCUSS_IT");
            CHECK(second.size()==2&&second[0].find("_OPENS")==std::string::npos
                  &&second[1].find("member-model_OPENS")!=std::string::npos&&second[1].find("model-b_OPENS")!=std::string::npos);
            JsonPtr snap=json_of(http("GET","/api/sessions/"+sid,"",code));
            J *entries=get(snap.get(),"transcript");
            J *last=alen(entries)?at(entries,alen(entries)-1):nullptr;
            CHECK(last&&!strcmp(sget(last,"role"),"discussion")&&!strcmp(sget(last,"status"),"done")&&!strcmp(sget(last,"conclusion"),"THE_CONCLUSION")
                  &&alen(get(last,"members"))==3&&alen(get(last,"statements"))==6);
            CHECK(last&&!strcmp(sget(at(get(last,"statements"),5),"text"),"member-chat_ANSWERS"));
            CHECK(access((std::string(a.root)+"/conclusion.txt").c_str(),F_OK)!=0);
        }
        // DeskCode goes on from the conclusion.
        wait_done(prompt(R"({"prompt":"AFTER_DISCUSSION"})"));
        {
            const auto after=bodies_for("model-b","AFTER_DISCUSSION");
            CHECK(!after.empty()&&after.front().find("THE_CONCLUSION")!=std::string::npos&&after.front().find("member-chat_ANSWERS")!=std::string::npos);
        }
        // A reviewer speaks only about turns that changed files, and its
        // verdict sends DeskCode back once, until it passes.
        http("PATCH","/api/sessions/"+sid+"/members/"+reviewer_id,R"({"join":true,"review":true,"autofix":true})",code);
        CHECK(code==200);
        mark=events.size();
        wait_done(prompt(R"({"prompt":"NOTHING_CHANGED"})"));
        CHECK(member_said(mark,reviewer_id).empty()&&reviews==0);
        const std::string reviewed=prompt(R"({"prompt":"REVIEW_FLOW"})");
        wait_done(reviewed);
        auto verdict=[&](const char *value){
            return [value,&reviewer_id](const SseEvent &e){return e.name=="member_turn"&&reviewer_id==sget(e.data.get(),"member_id")&&!strcmp(sget(e.data.get(),"verdict"),value);};
        };
        CHECK(events.wait(verdict("changes"),5,mark)>=0);
        const int sent=events.wait([](const SseEvent &e){return e.name=="user_message"&&json_object_get_int(get(e.data.get(),"fix_round"))==1;},10,mark);
        CHECK(sent>=0);
        std::string fix;
        if(sent>=0){
            std::lock_guard lock(events.mutex);
            fix=sget(events.events[static_cast<size_t>(sent)].data.get(),"turn_id");
        }
        wait_done(fix);
        CHECK(events.wait(verdict("pass"),5,mark)>=0&&reviews==2);
        CHECK(access((std::string(a.root)+"/review-fix.txt").c_str(),F_OK)==0);
        {
            std::lock_guard lock(events.mutex);
            for(size_t i=mark;i<events.events.size();i++)
                if(events.events[i].name=="turn_done"&&fix==sget(events.events[i].data.get(),"turn_id"))CHECK(!get(events.events[i].data.get(),"fix_round"));
        }
        // Asked by name, it reviews an earlier turn or the whole conversation.
        http("POST","/api/sessions/"+sid+"/prompt",R"({"prompt":"look at it","review":"session"})",code);
        CHECK(code==400);
        http("POST","/api/sessions/"+sid+"/prompt",R"({"prompt":"@Reviewer look","review":"no-such-turn"})",code);
        CHECK(code==404);
        mark=events.size();
        wait_done(prompt(R"({"prompt":"@Reviewer look","review":")"+reviewed+R"("})"));
        CHECK(events.wait(verdict("pass"),5,mark)>=0&&reviews==3);
        {
            const auto seen=bodies_for("member-model","@Reviewer look");
            CHECK(!seen.empty()&&seen.back().find("review.txt")!=std::string::npos);
        }
        http("PATCH","/api/sessions/"+sid+"/members/"+reviewer_id,R"({"join":false,"review":false,"autofix":false})",code);
        CHECK(code==200);
        http("DELETE","/api/sessions/"+sid+"/members/"+tester_id,"",code);
        CHECK(code==200);
        http("DELETE","/api/sessions/"+sid+"/members/"+tester_id,"",code);
        CHECK(code==404);
    }
    events.finish();
    kill(spid,SIGTERM);{int st=0;waitpid(spid,&st,0);}
    // The lock went away with the daemon.
    CHECK(conversation_user(a,cid).empty());

    // 11. A new daemon continues the saved conversation.
    spid=start_serve("two",port);
    base="http://127.0.0.1:"+std::to_string(port);
    JsonPtr resumed=json_of(http("POST","/api/sessions",R"({"resume":")"+cid+R"("})",code));
    CHECK(code==201);
    J *again=get(resumed.get(),"session");
    const std::string rsid=sget(again,"id");
    CHECK(cid==sget(again,"conversation_id")&&bget(again,"saved")&&!strcmp(sget(again,"title"),"Renamed v2")&&!strcmp(sget(again,"mode"),"full"));
    {
        std::string all=json_object_to_json_string(get(again,"transcript"));
        CHECK(all.find("after rewind")!=std::string::npos&&all.find("EDIT_FLOW")==std::string::npos);
        CHECK(all.find("REVIEWER_SAYS")!=std::string::npos&&all.find("Reviewer")!=std::string::npos);
        // The discussion comes back as one entry, with everyone's words.
        bool discussed=false;
        for(size_t i=0;i<alen(get(again,"transcript"));i++){
            J *entry=at(get(again,"transcript"),i);
            if(strcmp(sget(entry,"role"),"discussion"))continue;
            discussed=!strcmp(sget(entry,"conclusion"),"THE_CONCLUSION")&&alen(get(entry,"statements"))==6&&alen(get(entry,"members"))==3
                      &&json_object_get_int(get(entry,"rounds"))==2&&*sget(entry,"turn_id");
        }
        CHECK(discussed);
        J *kept=get(again,"members");
        CHECK(alen(kept)==2&&!strcmp(sget(at(kept,0),"name"),"Reviewer")&&!bget(at(kept,0),"join")
              &&!strcmp(sget(at(kept,1),"name"),"Builder")&&!strcmp(sget(at(kept,1),"permission"),"write"));
    }
    CHECK(conversation_user(a,cid)=="serve");
    {
        ConversationLock other;
        CHECK(!other.acquire(a,cid,"terminal",0,0.2));
        CHECK(*conversation_busy_text("serve"));
    }
    {
        JsonPtr twice=json_of(http("POST","/api/sessions",R"({"resume":")"+cid+R"("})",code));
        CHECK(code==409&&rsid==sget(twice.get(),"session_id"));
        http("POST","/api/sessions",R"({"resume":"0123456789abcdef0123456789abcdef"})",code);
        CHECK(code==404);
    }
    {
        SseCollector resumed_events;
        resumed_events.start(base+"/api/sessions/"+rsid+"/events",token);
        CHECK(resumed_events.wait([](const SseEvent &e){return e.name=="snapshot";})>=0);
        JsonPtr accepted=json_of(http("POST","/api/sessions/"+rsid+"/prompt",R"({"prompt":"RESUMED_FLOW"})",code));
        const std::string turn=sget(accepted.get(),"turn_id");
        CHECK(resumed_events.wait([&](const SseEvent &e){return e.name=="turn_done"&&turn==sget(e.data.get(),"turn_id");},30)>=0);
        resumed_events.finish();
        std::lock_guard lock(bodies_mutex);
        const std::string &last=bodies.back();
        CHECK(last.find("RESUMED_FLOW")!=std::string::npos&&last.find("SUMMARY_OF_WORK")!=std::string::npos);
    }
    // Words anywhere in the conversation find it, whoever said them.
    {
        JsonPtr found=json_of(http("GET","/api/search?q=the_conc","",code));
        J *hits=get(found.get(),"results");
        CHECK(code==200&&alen(hits)==1&&cid==sget(at(hits,0),"id")&&!strcmp(sget(at(hits,0),"title"),"Renamed v2"));
        CHECK(alen(hits)&&strstr(sget(at(hits,0),"snippet"),"THE_CONCLUSION"));
        JsonPtr none=json_of(http("GET","/api/search?q=nowhere-to-be-found","",code));
        CHECK(code==200&&!alen(get(none.get(),"results")));
        http("GET","/api/search?q=","",code);
        CHECK(code==400);
    }
    // 12. Closing with forget deletes the saved conversation.
    {
        JsonPtr closed=json_of(http("DELETE","/api/sessions/"+rsid+"?forget=1","",code));
        CHECK(code==200&&bget(closed.get(),"forgotten"));
        JsonPtr meta(history_meta(a,cid));
        CHECK(meta&&bget(meta.get(),"deleted"));
        JsonPtr list(history_list(a));
        CHECK(alen(list.get())==0);
        CHECK(conversation_user(a,cid).empty());
        http("GET","/api/sessions/"+rsid,"",code);
        CHECK(code==404);
    }
    // 13. "/name args" runs a custom command of the workspace, as in the terminal.
    {
        const std::string dir=std::string(a.root)+"/.deskcode/commands";
        CHECK(!mkdirs(dir.c_str(),0700));
        const std::string body="---\ndescription: Shout\n---\nSLASH_EXPANDED $ARGUMENTS\n";
        CHECK(!atomic_file((dir+"/shout.md").c_str(),body.data(),body.size(),0600));
        JsonPtr made=json_of(http("POST","/api/sessions",R"({"profile":"serve-v2","mode":"ask"})",code));
        CHECK(code==201);
        const std::string slash_sid=sget(get(made.get(),"session"),"id");
        SseCollector slash_events;
        slash_events.start(base+"/api/sessions/"+slash_sid+"/events",token);
        CHECK(slash_events.wait([](const SseEvent &e){return e.name=="snapshot";})>=0);
        JsonPtr accepted=json_of(http("POST","/api/sessions/"+slash_sid+"/prompt",R"({"prompt":"/shout loudly"})",code));
        const std::string turn=sget(accepted.get(),"turn_id");
        CHECK(slash_events.wait([&](const SseEvent &e){return e.name=="turn_done"&&turn==sget(e.data.get(),"turn_id");},30)>=0);
        slash_events.finish();
        CHECK(model_saw("SLASH_EXPANDED loudly"));
        http("DELETE","/api/sessions/"+slash_sid+"?forget=1","",code);
        CHECK(code==200);
    }
    // Every tool_call names its tool for clients that label calls themselves.
    CHECK(events.wait([](const SseEvent &e){
        return e.name=="update"&&!strcmp(sget(get(e.data.get(),"update"),"sessionUpdate"),"tool_call")&&*sget(get(get(e.data.get(),"update"),"_meta"),"tool");
    },1)>=0);
    kill(spid,SIGTERM);{int st=0;waitpid(spid,&st,0);}
    // 14. --no-session starts without a session, and DESK_SERVE_WATCH_PARENT
    // stops serve when the process that started it goes away.
    {
        const std::string port_file=std::string(a.root)+"/serve-watch.port";
        int up[2],go[2];
        CHECK(!pipe(up)&&!pipe(go));
        pid_t middle=fork();CHECK(middle>=0);
        if(!middle){
            close(up[0]);close(go[1]);
            pid_t inner=fork();
            if(!inner){
                close(up[1]);close(go[0]);
                int devnull=open("/dev/null",O_WRONLY);
                if(devnull>=0){dup2(devnull,2);close(devnull);}
                setenv("DESK_SERVE_TOKEN",token.c_str(),1);
                setenv("DESK_SERVE_WATCH_PARENT","1",1);
                execl("./build/desk","desk","--no-sandbox","--lang","en","--workspace",a.root,"serve","--port","0","--no-session","--port-file",port_file.c_str(),static_cast<char *>(nullptr));
                _exit(127);
            }
            (void)!write(up[1],&inner,sizeof inner);
            char byte=0;
            (void)!read(go[0],&byte,1);
            _exit(0);
        }
        close(up[1]);close(go[0]);
        pid_t inner=0;
        CHECK(read(up[0],&inner,sizeof inner)==static_cast<ssize_t>(sizeof inner));
        close(up[0]);
        int watch_port=0;
        for(int i=0;i<200&&watch_port<=0;i++){
            char *p=read_bytes(port_file.c_str(),32,nullptr);
            if(p){watch_port=atoi(p);free(p);}
            if(watch_port<=0)usleep(25000);
        }
        CHECK(watch_port>0);
        base="http://127.0.0.1:"+std::to_string(watch_port);
        JsonPtr listed=json_of(http("GET","/api/sessions","",code));
        CHECK(code==200&&alen(get(listed.get(),"sessions"))==0);
        (void)!write(go[1],"x",1);
        close(go[1]);
        {int st=0;waitpid(middle,&st,0);}
        // Orphaned serve notices within a second and exits.
        auto gone=[](pid_t pid){
            char path[64];snprintf(path,sizeof path,"/proc/%d/stat",static_cast<int>(pid));
            char *stat=read_bytes(path,512,nullptr);
            if(!stat)return true;
            const char *close_paren=strrchr(stat,')');
            const bool zombie=close_paren&&close_paren[1]==' '&&close_paren[2]=='Z';
            free(stat);
            return zombie;
        };
        bool exited=false;
        for(int i=0;i<200&&!(exited=gone(inner));i++)usleep(25000);
        CHECK(exited);
        if(!exited)kill(inner,SIGKILL);
    }
    // A token from the environment never reaches the log.
    for(const char *tag:{"one","two"}){
        char *log=read_bytes((std::string(a.root)+"/serve-"+tag+".log").c_str(),65536,nullptr);
        CHECK(log&&strstr(log,"listening on")&&!strstr(log,token.c_str())&&strstr(log,"DESK_SERVE_TOKEN"));
        free(log);
    }
    stop_lm=true;if(lm_thr.joinable())lm_thr.join();close(lm);
    app_cleanup(&a);
}
static void test_add_model_ui_and_bracketed_paste(){
    CHECK(clean_secret_input("\033[200~  sk-secret-abc \033[201~\r\n")=="sk-secret-abc");
    App a=fresh();
    std::string models_json="{\"data\":[{\"id\":\"alpha-model\",\"context_length\":1048576}";
    for(int i=2;i<=25;i++)models_json+=",{\"id\":\"model-"+std::to_string(i)+"\"}";
    models_json+="]}";
    const char *responses[]={models_json.c_str()};
    J *probe=config("probe","openai");json_object_put(a.config);a.config=probe;
    pid_t server=fake_server(&a,responses,1);
    const std::string base=sget(a.config,"base_url");
    int master=-1;
    winsize window{19,45,0,0};
    pid_t child=forkpty(&master,nullptr,nullptr,&window);
    CHECK(child>=0);
    if(!child){
        unsetenv("DESK_NO_ARROW");
        setenv("TERM","xterm-256color",1);
        setenv("NO_COLOR","1",1);
        execl("./build/desk","desk","--lang","en","--workspace",a.root,static_cast<char *>(nullptr));
        _exit(127);
    }
    std::string output;
    CHECK(terminal_until(master,output,"First run: choose Add model"));
    output.clear();type_terminal(master,output,"\r");
    CHECK(terminal_until(master,output,"Add model"));
    CHECK(terminal_until(master,output,"Qwen"));
    output.clear();type_terminal(master,output,"5\r");
    CHECK(terminal_until(master,output,"[qwen]"));
    output.clear();type_terminal(master,output,"\r");
    CHECK(terminal_until(master,output,"API URL [https://"));
    CHECK(output.find("…]:")!=std::string::npos);
    output.clear();type_terminal(master,output,base+"\r");
    CHECK(terminal_until(master,output,"API Key:"));
    output.clear();type_terminal(master,output,"\x1b[200~sk-pasted-456\x1b[201~\r");
    CHECK(terminal_until(master,output,"Choose a model (25 available)"));
    CHECK(terminal_until(master,output,"1. alpha-model"));
    output.clear();type_terminal(master,output,"1\r");
    CHECK(terminal_until(master,output,"Confirm model configuration"));
    CHECK(terminal_until(master,output,"1048576"));
    CHECK(terminal_until(master,output,"Save without testing"));
    output.clear();type_terminal(master,output,"3\r");
    CHECK(terminal_until(master,output,"Window in tokens"));
    output.clear();type_terminal(master,output,"1M\r");
    CHECK(terminal_until(master,output,"1000000"));
    output.clear();type_terminal(master,output,"2\r");
    CHECK(terminal_until(master,output,"Saved and selected this model."));
    output.clear();type_terminal(master,output,"0\r");
    CHECK(reap_pty(master,child,&output)==0);
    server_done(server);
    App saved{};CHECK(!store_load(&saved));
    J *profile=get(get(saved.store,"profiles"),"qwen");
    CHECK(profile);
    CHECK(!strcmp(sget(profile,"model"),"alpha-model"));
    CHECK(!strcmp(sget(profile,"api_key"),"sk-pasted-456"));
    CHECK(iget(profile,"reported_context_window",0)==1048576);
    CHECK(model_context_window(profile)==1000000);
    app_cleanup(&saved);
    app_cleanup(&a);
}
int main(int argc,char **argv){
    if(argc==2&&!strcmp(argv[1],"--mcp-fixture"))return mcp_fixture();
    curl_global_init(CURL_GLOBAL_DEFAULT);
    // The pty harness cannot emulate a pinned composer region at the bottom of
    // the screen, so keep the inline status line for the assertions.
    setenv("DESK_NO_COMPOSER","1",1);
    setenv("DESK_NO_TOUR","1",1);
    setenv("DESK_NO_LSP","1",1);
    setenv("DESK_NO_USER_SKILLS","1",1);
    char directory[]="/tmp/desk-c-test-XXXXXX";
    CHECK(mkdtemp(directory));
    CHECK(realpath(directory,sandbox));
    const bool verbose_test=getenv("DESK_VERBOSE_TEST")!=nullptr;
    // DESK_TEST_ONLY=name runs only the steps whose call contains name.
    const char *only=getenv("DESK_TEST_ONLY");
    auto run_step=[&](const char *label,const std::function<void()> &fn){
        if(only&&*only&&!strstr(label,only))return;
        if(verbose_test){fprintf(stderr,"[test] %s\n",label);fflush(stderr);}
        fn();
    };
#define RUN_STEP(call) run_step(#call,[&]{call;})
    RUN_STEP(test_layout_and_markdown());
    RUN_STEP(test_diff_preview());
    RUN_STEP(test_headless());
    RUN_STEP(test_provider_presets());
    RUN_STEP(test_add_model_ui_and_bracketed_paste());
    RUN_STEP(test_mcp());
    RUN_STEP(test_http_reuse());
    RUN_STEP(test_tool_configuration());
    RUN_STEP(test_approval_modes());
    RUN_STEP(test_streaming());
    RUN_STEP(test_streamed_tools());
    RUN_STEP(test_reasoning_modes());
    RUN_STEP(test_assisted_worker());
    RUN_STEP(test_chat_mode_menu());
    RUN_STEP(test_chat_exit_paths());
    RUN_STEP(test_compact_output());
    RUN_STEP(test_exit_during_work());
    RUN_STEP(test_compact_approval());
    RUN_STEP(test_chat_history_scroll());
    RUN_STEP(test_large_chat_history());
    RUN_STEP(test_prompt_recall_and_context());
    RUN_STEP(test_stream_usage_and_tail_utf8());
    RUN_STEP(test_code_outline_and_project_guide());
    RUN_STEP(test_mentions_paste_and_multimodal());
    RUN_STEP(test_v1_13_features());
    RUN_STEP(test_v1_14_features());
    RUN_STEP(test_v1_15_features());
    RUN_STEP(test_v1_16_features());
    RUN_STEP(test_v1_17_features());
    RUN_STEP(test_v1_18_features());
    RUN_STEP(test_cpp_optimizations());
    RUN_STEP(test_session_events());
    RUN_STEP(test_context_for_model());
    RUN_STEP(test_member_basics());
    RUN_STEP(test_parallel_command());
    RUN_STEP(test_terminal_tour());
    RUN_STEP(test_serve_v2());
    RUN_STEP(test_plan_rewind_session());
    RUN_STEP(test_chat_actions_layout());
    RUN_STEP(test_menu_navigation_and_resize());
    RUN_STEP(test_persistent_conversations());
    RUN_STEP(test_guided_approval());
    RUN_STEP(test_line_editing());
    RUN_STEP(test_queued_editing());
    RUN_STEP(test_conversation_picker());
    RUN_STEP(test_thinking_timer());
    RUN_STEP(test_background_conversations());
    RUN_STEP(test_picker_approval_status());
    RUN_STEP(test_picker_failed_status());
    RUN_STEP(test_model_switch_requests());
    RUN_STEP(test_utf8());
    RUN_STEP(test_files());
    RUN_STEP(test_search_and_edit());
    RUN_STEP(test_config());
    RUN_STEP(test_migration());
    RUN_STEP(test_process());
    RUN_STEP(test_context_and_validation());
    RUN_STEP(test_openai_loop());
    RUN_STEP(test_anthropic_loop());
    RUN_STEP(test_failed_task());
    RUN_STEP(test_edit_workflow());
    RUN_STEP(test_recovery_and_loops());
    RUN_STEP(test_native_error_flags());
    RUN_STEP(test_menu());
    RUN_STEP(test_parallel_tasks());
    RUN_STEP(test_removed_tasks());
    RUN_STEP(test_parallel_resources());
    RUN_STEP(test_task_switch_approval());
    RUN_STEP(test_task_switch_approval(false));
    RUN_STEP(test_language_preferences());
    RUN_STEP(test_english_menu());
    RUN_STEP(test_no_extra_model_prompts());
    RUN_STEP(test_numeric_request());
    RUN_STEP(test_numeric_settings());
    RUN_STEP(test_settings_redraw());
#undef RUN_STEP
    curl_global_cleanup();
    // Keep the sandbox after a failure for inspection; a passing run cleans up
    // so repeated runs do not pile up /tmp/desk-c-test-* directories.
    std::error_code removed;
    std::filesystem::remove_all(sandbox,removed);
    if(removed)fprintf(stderr,"warning: cannot remove %s: %s\n",sandbox,removed.message().c_str());
    printf("PASS: %d assertions; file/search/edit/config/process/context/recovery/OpenAI/Anthropic/menu/parallel/resume/approval/locks integration.\n",checks.load());
    return 0;
}
