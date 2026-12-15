// Daemon server (`desk serve`), terminal attach client (`desk attach`), and
// native cross-platform OS notifications.
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include "desk.hpp"
#include "mcp.hpp"
#include "session_events.hpp"
#include "tasks.hpp"
#include <curl/curl.h>
#include <openssl/evp.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include "windows/win.hpp"
using SockFd=SOCKET;
constexpr SockFd BAD_SOCK=INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
using SockFd=int;
constexpr SockFd BAD_SOCK=-1;
#endif

namespace {
void close_socket(SockFd s){
    if(s==BAD_SOCK)return;
#ifdef _WIN32
    shutdown(s,SD_BOTH);
    closesocket(s);
#else
    shutdown(s,SHUT_RDWR);
    close(s);
#endif
}
bool send_all(SockFd s,std::string_view data){
    size_t off=0;
    while(off<data.size()){
#ifdef _WIN32
        int n=send(s,data.data()+off,static_cast<int>((std::min)(data.size()-off,static_cast<size_t>(65536))),0);
        if(n<=0)return false;
#else
        ssize_t n=send(s,data.data()+off,data.size()-off,
#ifdef MSG_NOSIGNAL
            MSG_NOSIGNAL
#else
            0
#endif
        );
        if(n<0&&errno==EINTR)continue;
        if(n<=0)return false;
#endif
        off+=static_cast<size_t>(n);
    }
    return true;
}
std::string clean_notify_text(const char *raw,size_t limit){
    if(!raw)return {};
    // Copy whole characters only, so the limit never splits one: dropping just
    // the continuation bytes of a cut character would leave its lead byte, and
    // the result would fail the UTF-8 check below.
    std::string out;
    for(size_t i=0;raw[i];){
        const auto c=static_cast<unsigned char>(raw[i]);
        if(c<0x80){
            i++;
            if(c=='\n'||c=='\r'||c=='\t'){
                if(out.empty()||out.back()==' ')continue;
                if(out.size()+1>limit)break;
                out+=' ';
            }else if(c>=32&&c!=127){
                if(out.size()+1>limit)break;
                out+=static_cast<char>(c);
            }
            continue;
        }
        const size_t length=(c>>5)==0x6?2:(c>>4)==0xe?3:(c>>3)==0x1e?4:0;
        size_t present=1;
        while(length&&present<length&&(static_cast<unsigned char>(raw[i+present])&0xc0)==0x80)present++;
        if(!length||present<length){i+=present;continue;}
        if(out.size()+length>limit)break;
        out.append(raw+i,length);
        i+=length;
    }
    return valid_utf8(out)?out:std::string("DeskCode");
}
bool env_on(const char *name){
    const char *v=env_value(name);
    return v&&*v&&strcmp(v,"0")&&
#ifdef _WIN32
        _stricmp(v,"false")&&_stricmp(v,"off");
#else
        strcasecmp(v,"false")&&strcasecmp(v,"off");
#endif
}
std::string json_str(J *v){
    return json_object_to_json_string_ext(v,JSON_C_TO_STRING_PLAIN);
}
} // namespace

void notify_user_event(const App &app,const char *title,const char *body){
    const std::string safe_title=clean_notify_text(title,120);
    const std::string safe_body=clean_notify_text(body,240);
    if(const char *cap=env_value("DESK_NOTIFY_CAPTURE");cap&&*cap){
        JsonPtr entry(obj());
        put(entry.get(),"title",str(safe_title.c_str()));
        put(entry.get(),"body",str(safe_body.c_str()));
        std::string line=json_str(entry.get())+"\n";
#ifdef _WIN32
        FILE *fp=_wfopen(wide(cap).c_str(),L"ab");
#else
        FILE *fp=fopen(cap,"ab");
#endif
        if(fp){fwrite(line.data(),1,line.size(),fp);fclose(fp);}
        return;
    }
    if(!app.notify&&!env_on("DESK_NOTIFY"))return;
#ifdef _WIN32
    const char *sysroot=env_value("SystemRoot");
    if(!sysroot)return;
    std::wstring exe=wide(sysroot)+L"\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
    auto ps_esc=[](const std::string &s){
        std::string r;for(char c:s){if(c=='\'')r+="''";else r+=c;}return r;
    };
    std::string script="Add-Type -AssemblyName System.Windows.Forms; "
        "$n=New-Object System.Windows.Forms.NotifyIcon; "
        "$n.Icon=[System.Drawing.SystemIcons]::Information; $n.Visible=$true; "
        "$n.ShowBalloonTip(4000,'"+ps_esc(safe_title)+"','"+ps_esc(safe_body)+"',[System.Windows.Forms.ToolTipIcon]::Info); "
        "Start-Sleep -Milliseconds 1500; $n.Dispose()";
    std::wstring wscript=wide(script);
    std::string b64(((wscript.size()*sizeof(wchar_t)+2)/3)*4,'\0');
    EVP_EncodeBlock(reinterpret_cast<unsigned char *>(b64.data()),reinterpret_cast<const unsigned char *>(wscript.data()),static_cast<int>(wscript.size()*sizeof(wchar_t)));
    std::wstring cmd=quote_arg(exe)+L" -NoLogo -NoProfile -NonInteractive -WindowStyle Hidden -EncodedCommand "+wide(b64);
    STARTUPINFOW si{};si.cb=sizeof si;PROCESS_INFORMATION pi{};
    if(CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi)){
        CloseHandle(pi.hThread);CloseHandle(pi.hProcess);
    }
#else
    pid_t pid=fork();
    if(pid==0){
        pid_t grand=fork();
        if(grand==0){
            int nullfd=open("/dev/null",O_RDWR|O_CLOEXEC);
            if(nullfd>=0){dup2(nullfd,0);dup2(nullfd,1);dup2(nullfd,2);if(nullfd>2)close(nullfd);}
#ifdef __APPLE__
            execlp("osascript","osascript",
                   "-e","on run argv",
                   "-e","display notification (item 2 of argv) with title (item 1 of argv)",
                   "-e","end run",
                   "--",safe_title.c_str(),safe_body.c_str(),static_cast<char *>(nullptr));
#else
            execlp("notify-send","notify-send","--app-name=DeskCode",safe_title.c_str(),safe_body.c_str(),static_cast<char *>(nullptr));
#endif
            _exit(0);
        }
        _exit(0);
    }
    if(pid>0){int st=0;while(waitpid(pid,&st,0)<0&&errno==EINTR){}}
#endif
}

namespace {
constexpr const char *WEB_CONSOLE_HTML=R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>DeskCode Serve</title>
<style>
:root{--bg:#0d1117;--panel:#161b22;--border:#30363d;--fg:#e6edf3;--dim:#8b949e;--acc:#58a6ff;--ok:#3fb950;--warn:#d29922;--err:#f85149}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:14px/1.55 ui-sans-serif,system-ui,-apple-system,sans-serif;display:flex;height:100vh;overflow:hidden}
aside{width:260px;background:var(--panel);border-right:1px solid var(--border);display:flex;flex-direction:column;padding:14px;gap:10px}
.brand{font-weight:700;font-size:16px;display:flex;justify-content:space-between;align-items:center}
button,select,input,textarea{background:#0d1117;color:var(--fg);border:1px solid var(--border);border-radius:8px;padding:7px 11px;font:inherit}
button{cursor:pointer;background:#21262d}button.primary{background:#1f6feb;border-color:#1f6feb;color:#fff}
.sess-list{flex:1;overflow:auto;display:flex;flex-direction:column;gap:6px}
.sess-item{padding:8px 10px;border-radius:8px;border:1px solid transparent;cursor:pointer;font-size:13px}
.sess-item.active{background:#1f2937;border-color:var(--acc)}
main{flex:1;display:flex;flex-direction:column;min-width:0}
header{padding:10px 16px;border-bottom:1px solid var(--border);background:var(--panel);display:flex;gap:10px;align-items:center;flex-wrap:wrap}
#log{flex:1;overflow:auto;padding:18px;display:flex;flex-direction:column;gap:12px}
.msg{padding:11px 14px;border-radius:10px;border:1px solid var(--border);background:var(--panel);white-space:pre-wrap;word-break:break-word}
.msg.user{border-color:#1f6feb;background:#121d2f}.msg.tool{font-family:ui-monospace,monospace;font-size:12.5px;color:var(--dim)}
#approval{display:none;margin:0 18px;padding:12px 14px;border-radius:10px;border:1px solid var(--warn);background:#2a2111;align-items:center;justify-content:space-between;gap:12px}
footer{padding:12px 18px;border-top:1px solid var(--border);background:var(--panel);display:flex;gap:10px}
textarea{flex:1;resize:none;height:52px}
.badge{font-size:12px;padding:2px 8px;border-radius:999px;border:1px solid var(--border);color:var(--dim)}
</style>
</head>
<body>
<aside>
  <div class="brand"><span>DeskCode Serve</span><span class="badge" id="ver"></span></div>
  <button class="primary" onclick="createSession()">+ New Session</button>
  <div class="sess-list" id="sessions"></div>
</aside>
<main>
  <header>
    <strong id="curTitle">No session</strong>
    <select id="modeSel" onchange="changeMode()">
      <option value="ask">Mode: Ask</option>
      <option value="edit">Mode: Auto-Edit</option>
      <option value="plan">Mode: Plan</option>
      <option value="full">Mode: Full</option>
    </select>
    <label class="badge"><input type="checkbox" id="noNet" onchange="changeMode()"> No-Net Sandbox</label>
    <span class="badge" id="statusBadge">Idle</span>
    <span class="badge" id="tokBadge">0 tokens</span>
    <button onclick="cancelTurn()">Stop</button>
  </header>
  <div id="log"></div>
  <div id="approval">
    <div><strong id="apTitle">Approval required</strong><div id="apDesc" style="font-family:monospace;font-size:12px;margin-top:4px"></div></div>
    <div style="display:flex;gap:8px"><button class="primary" onclick="decide(true)">Allow</button><button onclick="decide(false)">Deny</button></div>
  </div>
  <footer>
    <textarea id="promptBox" placeholder="Ask DeskCode across any connected terminal or browser... (Enter to send, Shift+Enter for newline)"></textarea>
    <button class="primary" onclick="sendPrompt()">Send</button>
  </footer>
</main>
<script>
const qs=new URLSearchParams(location.search);
const tok=qs.get('token')||localStorage.getItem('desk_serve_token')||'';
if(qs.get('token'))localStorage.setItem('desk_serve_token',tok);
let cur='',es=null,streamDiv=null,pendingReq='';
async function api(path,opts={}){
  const headers=Object.assign({'Content-Type':'application/json'},opts.headers||{});
  if(tok)headers['Authorization']='Bearer '+tok;
  const r=await fetch(path,Object.assign({},opts,{headers}));
  return r.json();
}
function addMsg(cls,text){const d=document.createElement('div');d.className='msg '+cls;d.textContent=text;const l=document.getElementById('log');l.appendChild(d);l.scrollTop=l.scrollHeight;return d;}
function showApproval(ap){
  const box=document.getElementById('approval');
  if(!ap){box.style.display='none';pendingReq='';return;}
  pendingReq=ap.request_id||'';
  document.getElementById('apTitle').textContent=ap.title||'Approval required';
  document.getElementById('apDesc').textContent=ap.description||'';
  box.style.display='flex';
}
async function refreshSessions(){
  const h=await api('/api/health');document.getElementById('ver').textContent='v'+(h.version||'');
  const data=await api('/api/sessions');
  const box=document.getElementById('sessions');box.innerHTML='';
  (data.sessions||[]).forEach(s=>{
    const el=document.createElement('div');el.className='sess-item'+(s.id===cur?' active':'');
    el.textContent=s.id+' · '+s.mode+(s.running?' (running)':'');
    el.onclick=()=>selectSession(s.id);box.appendChild(el);
  });
  if(!cur&&data.sessions&&data.sessions.length)selectSession(data.sessions[0].id);
}
async function createSession(){const r=await api('/api/sessions',{method:'POST',body:'{"mode":"edit"}'});if(r.session)await selectSession(r.session.id);refreshSessions();}
async function selectSession(id){
  cur=id;if(es){es.close();es=null;}streamDiv=null;
  document.getElementById('curTitle').textContent=id;
  document.getElementById('log').innerHTML='';
  const u='/api/sessions/'+encodeURIComponent(id)+'/events'+(tok?'?token='+encodeURIComponent(tok):'');
  es=new EventSource(u);
  es.addEventListener('snapshot',e=>{
    const s=JSON.parse(e.data);
    document.getElementById('modeSel').value=s.mode||'ask';
    document.getElementById('noNet').checked=!!s.no_net;
    document.getElementById('statusBadge').textContent=s.running?'Running':(s.state||'Idle');
    document.getElementById('tokBadge').textContent=(s.tokens||0)+' tokens';
    document.getElementById('log').innerHTML='';
    (s.transcript||[]).forEach(m=>addMsg(m.role==='user'?'user':(m.role==='tool'?'tool':'assistant'),m.text||''));
    showApproval(s.pending_approval||null);
  });
  es.addEventListener('user_message',e=>{streamDiv=null;addMsg('user',JSON.parse(e.data).text||'');document.getElementById('statusBadge').textContent='Running';});
  es.addEventListener('chunk',e=>{const t=JSON.parse(e.data).text||'';if(!streamDiv)streamDiv=addMsg('assistant','');streamDiv.textContent+=t;});
  es.addEventListener('assistant_text',e=>{const d=JSON.parse(e.data);if(!d.streamed)addMsg('assistant',d.text||'');streamDiv=null;});
  es.addEventListener('tool_start',e=>{const d=JSON.parse(e.data);addMsg('tool','▸ '+d.name+' '+(d.args||''));});
  es.addEventListener('permission_request',e=>showApproval(JSON.parse(e.data)));
  es.addEventListener('permission_resolved',()=>showApproval(null));
  es.addEventListener('turn_done',e=>{const d=JSON.parse(e.data);streamDiv=null;showApproval(null);document.getElementById('statusBadge').textContent=d.status||'Done';document.getElementById('tokBadge').textContent=(d.tokens||0)+' tokens';refreshSessions();});
  refreshSessions();
}
async function changeMode(){if(!cur)return;await api('/api/sessions/'+cur+'/mode',{method:'POST',body:JSON.stringify({mode:document.getElementById('modeSel').value,no_net:document.getElementById('noNet').checked})});}
async function sendPrompt(){
  const box=document.getElementById('promptBox');const text=box.value.trim();if(!text)return;
  if(!cur)await createSession();
  box.value='';
  await api('/api/sessions/'+cur+'/prompt',{method:'POST',body:JSON.stringify({prompt:text})});
}
async function decide(allow){if(!cur)return;await api('/api/sessions/'+cur+'/approve',{method:'POST',body:JSON.stringify({request_id:pendingReq,allow})});}
async function cancelTurn(){if(!cur)return;await api('/api/sessions/'+cur+'/cancel',{method:'POST',body:'{}'});}
document.getElementById('promptBox').addEventListener('keydown',e=>{if(e.key==='Enter'&&!e.shiftKey){e.preventDefault();sendPrompt();}});
refreshSessions();
</script>
</body>
</html>)HTML";

struct SseSubscriber {
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::string> events;
    size_t bytes=0;
    bool closed=false;
};

// A command an HTTP request hands to a session's worker and waits for.
struct CommandResult {
    std::mutex mutex;
    std::condition_variable cv;
    bool done=false;
    int status=200;
    JsonPtr body;
    void finish(int code,J *payload){
        std::lock_guard lock(mutex);
        status=code;
        body.reset(payload);
        done=true;
        cv.notify_all();
    }
};
struct WorkerCommand {
    enum Kind {Prompt,Compact,Rewind,Model} kind=Prompt;
    // Prompt: the request (with attachment tokens) and display, the words
    // the user typed; Rewind: the turn; Model: the profile name.
    std::string text,display,turn_id;
    // Prompt: what the members named in it review ("git", "session" or a
    // turn), and how many times a review has already sent DeskCode back.
    std::string review;
    int fix_round=0;
    // Prompt: a question for several AIs to discuss, who sits at the table
    // (member ids, MAIN_SEAT for DeskCode) and for how many rounds.
    int discuss=0;
    std::vector<std::string> seats;
    bool files=false;
    std::shared_ptr<CommandResult> result;
};

constexpr size_t TRANSCRIPT_LIMIT=1000;
constexpr size_t EVENT_LOG_LIMIT=4096;
constexpr size_t EVENT_LOG_BYTES=16*1024*1024;
constexpr size_t SUBSCRIBER_BYTES=32*1024*1024;
constexpr size_t SUBAGENT_LIMIT=32;
constexpr size_t MEMBER_LIMIT=8;
constexpr size_t SESSION_LIMIT=32;
// A review sends DeskCode back at most this many times on its own.
constexpr int FIX_ROUNDS=2;
constexpr int DISCUSSION_ROUNDS=3;
constexpr size_t TURN_DIFF_BYTES=24000;
constexpr size_t REVIEW_DIFF_BYTES=48000;

struct SharedSession {
    std::string id;
    std::unique_ptr<App> app;
    std::unique_ptr<session_events::ToolTracker> tools;
    std::string mode="ask";
    bool running=false;
    bool pending_flag=false;
    std::string pending_req_id,pending_title,pending_desc;
    JsonPtr pending_event;
    int pending_decision=-1; // -1 waiting, 0 deny, 1 allow
    std::string pending_option,pending_feedback;
    std::vector<JsonPtr> transcript;
    std::vector<std::shared_ptr<SseSubscriber>> subscribers;
    // Recent frames by event id, replayed to clients that reconnect.
    std::deque<std::pair<std::uint64_t,std::string>> event_log;
    size_t event_log_bytes=0;
    std::uint64_t event_seq=0;
    std::deque<WorkerCommand> queue;
    std::mutex mutex;
    std::condition_variable cv;
    std::atomic<bool> turn_cancelled{false};
    bool stop_worker=false;
    std::thread worker;
    // Only the worker thread touches app while it lives. HTTP threads read
    // these copies instead, which the worker refreshes under mutex, and leave
    // requested settings in mode/no_net for the worker to apply.
    std::string state="等待任务";
    std::uint64_t tokens=0;
    JsonPtr todos;
    bool no_net=false;
    std::string conversation_id,title,workspace,branch,profile,model,reasoning;
    bool saved=false;
    int context_percent=-1;
    TokenUsage turn_usage{},session_usage{};
    std::string cost_label;
    double updated=0;
    // Turns of this conversation, oldest first, for the change list.
    std::vector<std::string> turn_ids;
    std::map<std::string,JsonPtr> subagents;
    std::vector<std::string> subagent_order;
    JsonPtr mcp;
    std::string last_meta;
    ConversationLock lock;
    // Members invited into the conversation, in speaking order, and the
    // round being spoken: who speaks now and who still waits.
    std::vector<MemberDef> members;
    std::map<std::string,TokenUsage> member_usage;
    std::map<std::string,std::string> member_cost;
    std::string speaker;
    std::deque<std::string> round_queue;
    std::atomic<bool> member_cancel{false};
    // While several speak at once: what stops each of them.
    std::map<std::string,std::shared_ptr<std::atomic<bool>>> seat_cancel;
};

void apply_mode_str(App &a,const std::string &mode){
    a.yes=(mode=="full");
    a.auto_edit=(mode=="edit");
    a.plan_mode=(mode=="plan");
}
bool valid_mode_str(std::string_view m){
    return m=="ask"||m=="edit"||m=="plan"||m=="full";
}
double wall_time(){
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// Mutex held. Every frame carries an id; recent ones stay in the log so a
// client that reconnects with Last-Event-ID misses nothing.
void broadcast_sse(SharedSession &sess,const char *event_name,J *payload){
    const std::uint64_t id=++sess.event_seq;
    std::string frame="id: "+std::to_string(id)+"\nevent: "+event_name+"\ndata: "+json_str(payload)+"\n\n";
    sess.event_log_bytes+=frame.size();
    sess.event_log.emplace_back(id,frame);
    while(sess.event_log.size()>EVENT_LOG_LIMIT||(sess.event_log_bytes>EVENT_LOG_BYTES&&sess.event_log.size()>1)){
        sess.event_log_bytes-=sess.event_log.front().second.size();
        sess.event_log.pop_front();
    }
    for(auto it=sess.subscribers.begin();it!=sess.subscribers.end();){
        // A copy keeps the subscriber alive while it is locked: erasing the
        // list's reference may drop the last one once its client has left.
        const std::shared_ptr<SseSubscriber> sub=*it;
        bool drop=false;
        {
            std::lock_guard slock(sub->mutex);
            if(sub->closed)drop=true;
            else if(sub->bytes+frame.size()>SUBSCRIBER_BYTES){
                // A client too slow to keep up is dropped rather than silently
                // skipping events; it reconnects and replays or gets a snapshot.
                sub->closed=true;
                sub->cv.notify_all();
                drop=true;
            }else{
                sub->bytes+=frame.size();
                sub->events.push_back(frame);
                sub->cv.notify_all();
            }
        }
        if(drop)it=sess.subscribers.erase(it);
        else ++it;
    }
}
void broadcast_update(SharedSession &sess,J *update){
    // While a member speaks, everything it says and does names it.
    if(!sess.speaker.empty()&&json_object_is_type(update,json_type_object)){
        J *meta=get(update,"_meta");
        if(!json_object_is_type(meta,json_type_object)){
            meta=obj();
            put(update,"_meta",meta);
        }
        put(meta,"author",str(sess.speaker.c_str()));
    }
    JsonPtr event(obj());
    put(event.get(),"session_id",str(sess.id.c_str()));
    put(event.get(),"update",update);
    broadcast_sse(sess,"update",event.get());
}
void push_transcript(SharedSession &s,J *entry){
    s.transcript.emplace_back(entry);
    if(s.transcript.size()>TRANSCRIPT_LIMIT)s.transcript.erase(s.transcript.begin());
}
J *transcript_entry(const char *role,const std::string &text);
void emit_meta(SharedSession &s);

// Mutex held: a request joins the queue and every client sees it.
// attachments is what the user attached, as shown in the conversation.
void enqueue_prompt(SharedSession &s,WorkerCommand command,J *attachments,bool first){
    J *entry=transcript_entry("user",command.display);
    put(entry,"turn_id",str(command.turn_id.c_str()));
    JsonPtr event(obj());
    put(event.get(),"session_id",str(s.id.c_str()));
    put(event.get(),"text",str(command.display.c_str()));
    put(event.get(),"turn_id",str(command.turn_id.c_str()));
    for(J *target:{entry,event.get()}){
        if(alen(attachments))put(target,"attachments",copy(attachments));
        // Sent by a review rather than typed: which time it is.
        if(command.fix_round)put(target,"fix_round",json_object_new_int(command.fix_round));
    }
    push_transcript(s,entry);
    if(first)s.queue.push_front(std::move(command));
    else s.queue.push_back(std::move(command));
    broadcast_sse(s,"user_message",event.get());
    emit_meta(s);
    s.cv.notify_all();
}
J *transcript_entry(const char *role,const std::string &text){
    J *entry=obj();
    put(entry,"role",str(role));
    put(entry,"text",str(text.c_str()));
    return entry;
}
J *usage_json(const TokenUsage &usage){
    J *o=obj();
    put(o,"input",json_object_new_int64(static_cast<int64_t>(usage.input)));
    put(o,"output",json_object_new_int64(static_cast<int64_t>(usage.output)));
    put(o,"cache_read",json_object_new_int64(static_cast<int64_t>(usage.cache_read)));
    put(o,"total",json_object_new_int64(static_cast<int64_t>(usage.total())));
    if(usage.priced)put(o,"cost",json_number(usage.cost));
    return o;
}

// Branch of the repository holding root, read from HEAD without running git.
std::string workspace_branch(const std::string &root){
    std::error_code ec;
    fs::path dir=fs_path(root);
    for(int depth=0;depth<64;depth++){
        const fs::path dotgit=dir/".git";
        fs::path head;
        if(fs::is_directory(dotgit,ec))head=dotgit/"HEAD";
        else if(fs::is_regular_file(dotgit,ec)){
            size_t len=0;
            std::unique_ptr<char,decltype(&free)> bytes(read_bytes(path_text(dotgit).c_str(),4096,&len),free);
            std::string_view text(bytes?bytes.get():"",bytes?len:0);
            if(text.starts_with("gitdir:")){
                text.remove_prefix(7);
                while(!text.empty()&&(text.front()==' '||text.front()=='\t'))text.remove_prefix(1);
                while(!text.empty()&&(text.back()=='\n'||text.back()=='\r'||text.back()==' '))text.remove_suffix(1);
                fs::path gitdir=fs_path(text);
                if(gitdir.is_relative())gitdir=dir/gitdir;
                head=gitdir/"HEAD";
            }
        }
        if(!head.empty()){
            size_t len=0;
            std::unique_ptr<char,decltype(&free)> bytes(read_bytes(path_text(head).c_str(),4096,&len),free);
            if(!bytes)return {};
            std::string text(bytes.get(),len);
            while(!text.empty()&&(text.back()=='\n'||text.back()=='\r'))text.pop_back();
            if(text.starts_with("ref: refs/heads/"))return text.substr(16);
            if(text.starts_with("ref: "))return text.substr(5);
            return text.size()>=12?text.substr(0,12):text;
        }
        if(!dir.has_parent_path()||dir.parent_path()==dir)break;
        dir=dir.parent_path();
    }
    return {};
}

// Worker thread, mutex held: take the latest requested mode and network
// setting, so a change from the console applies from the next tool call.
void apply_requested_settings(SharedSession &s){
    apply_mode_str(*s.app,s.mode);
    s.app->sandbox_no_net=s.no_net;
}
// Worker thread, mutex held: refresh what snapshots show.
void publish_progress(SharedSession &s){
    App &app=*s.app;
    s.state=app.state;
    s.tokens=app.task_tokens;
    s.todos.reset(app.todos?copy(app.todos):nullptr);
    s.context_percent=app.context_percent;
    s.turn_usage=app.turn_usage;
    s.session_usage=app.session_usage;
    s.cost_label=app.session_usage.priced?usage_cost_label(app.config,app.session_usage.cost):std::string();
    s.profile=sget(app.config,"profile");
    s.model=sget(app.config,"model");
    s.reasoning=sget(app.config,"reasoning_effort");
}

// Mutex held: the fields every listing and session_meta event share.
J *session_summary_json(SharedSession &s){
    J *o=obj();
    put(o,"id",str(s.id.c_str()));
    put(o,"cwd",str(s.workspace.c_str()));
    put(o,"mode",str(s.mode.c_str()));
    put(o,"no_net",json_object_new_boolean(s.no_net));
    put(o,"running",json_object_new_boolean(s.running));
    put(o,"awaiting_approval",json_object_new_boolean(s.pending_flag));
    put(o,"state",str(s.state.c_str()));
    put(o,"tokens",json_object_new_int64(static_cast<int64_t>(s.tokens)));
    put(o,"conversation_id",str(s.conversation_id.c_str()));
    put(o,"saved",json_object_new_boolean(s.saved));
    put(o,"title",str(s.title.c_str()));
    put(o,"workspace",str(s.workspace.c_str()));
    put(o,"branch",str(s.branch.c_str()));
    put(o,"profile",str(s.profile.c_str()));
    put(o,"model",str(s.model.c_str()));
    put(o,"reasoning_effort",str(s.reasoning.c_str()));
    put(o,"context_percent",json_object_new_int(s.context_percent));
    put(o,"queued",json_object_new_int64(static_cast<int64_t>(s.queue.size())));
    J *usage=obj();
    put(usage,"turn",usage_json(s.turn_usage));
    put(usage,"session",usage_json(s.session_usage));
    if(!s.cost_label.empty())put(usage,"cost_label",str(s.cost_label.c_str()));
    put(o,"usage",usage);
    put(o,"updated",json_object_new_double(s.updated));
    J *members=arr();
    for(const auto &member:s.members){
        J *item=member_json(member);
        if(auto found=s.member_usage.find(member.id);found!=s.member_usage.end())put(item,"usage",usage_json(found->second));
        if(auto found=s.member_cost.find(member.id);found!=s.member_cost.end())put(item,"cost_label",str(found->second.c_str()));
        add(members,item);
    }
    put(o,"members",members);
    J *round=obj(),*waiting=arr();
    for(const auto &id:s.round_queue)add(waiting,str(id.c_str()));
    put(round,"speaker",str(s.speaker.c_str()));
    put(round,"queue",waiting);
    put(o,"round",round);
    return o;
}

J *session_snapshot_json(SharedSession &s){
    J *o=session_summary_json(s);
    J *tr_arr=arr();
    for(const auto &e:s.transcript)add(tr_arr,copy(e.get()));
    put(o,"transcript",tr_arr);
    if(s.todos)put(o,"todos",copy(s.todos.get()));
    if(s.pending_flag&&s.pending_event)put(o,"pending_approval",copy(s.pending_event.get()));
    J *agents=arr();
    for(const auto &agent:s.subagent_order)if(auto found=s.subagents.find(agent);found!=s.subagents.end())add(agents,copy(found->second.get()));
    put(o,"subagents",agents);
    put(o,"event_id",json_object_new_int64(static_cast<int64_t>(s.event_seq)));
    return o;
}

// Mutex held: tell clients when anything they show about the session changed.
void emit_meta(SharedSession &s){
    JsonPtr meta(session_summary_json(s));
    json_object_object_del(meta.get(),"cwd");
    std::string text=json_str(meta.get());
    if(text==s.last_meta)return;
    s.last_meta=text;
    put(meta.get(),"session_id",str(s.id.c_str()));
    broadcast_sse(s,"session_meta",meta.get());
}

// Mutex held: write the conversation's metadata (title, model, mode).
bool save_meta(SharedSession &s){
    JsonPtr config(obj());
    put(config.get(),"profile",str(s.profile.c_str()));
    put(config.get(),"model",str(s.model.c_str()));
    if(!s.reasoning.empty())put(config.get(),"reasoning_effort",str(s.reasoning.c_str()));
    if(!history_save(*s.app,s.conversation_id,s.title,config.get(),false,s.mode=="full"?"full":s.mode=="edit"?"edit":"ask"))return false;
    s.updated=wall_time();
    return true;
}

// Mutex held: keep the invited members with the saved conversation.
bool save_members(SharedSession &s){
    if(!s.saved)return true;
    JsonPtr list(arr());
    for(const auto &member:s.members)add(list.get(),member_json(member));
    return history_save_members(*s.app,s.conversation_id,list.get());
}

// Workspace files and settings for HTTP threads, which must not touch a
// session's App: a private App with the same root, directory and store.
struct ScratchApp {
    App app;
    ScratchApp(const App &base,const std::string &root){
        snprintf(app.root,sizeof app.root,"%s",root.empty()?base.root:root.c_str());
        snprintf(app.config_dir,sizeof app.config_dir,"%s",base.config_dir);
        app.store=base.store?copy(base.store):obj();
        app.config=base.config?copy(base.config):obj();
    }
    ~ScratchApp(){
        json_object_put(app.store);
        json_object_put(app.config);
        app.store=app.config=nullptr;
    }
};

std::string url_decode(std::string_view in){
    std::string out;
    out.reserve(in.size());
    for(size_t i=0;i<in.size();i++){
        if(in[i]=='+')out+=' ';
        else if(in[i]=='%'&&i+2<in.size()&&std::isxdigit(static_cast<unsigned char>(in[i+1]))&&std::isxdigit(static_cast<unsigned char>(in[i+2]))){
            out+=static_cast<char>(strtol(std::string(in.substr(i+1,2)).c_str(),nullptr,16));
            i+=2;
        }else out+=in[i];
    }
    return out;
}
// scheme://host[:port] of a URL, without credentials, path or query.
std::string safe_origin(std::string_view url){
    const size_t scheme=url.find("://");
    if(scheme==std::string_view::npos)return {};
    std::string_view rest=url.substr(scheme+3);
    rest=rest.substr(0,rest.find_first_of("/?#"));
    if(const size_t at=rest.rfind('@');at!=std::string_view::npos)rest.remove_prefix(at+1);
    return std::string(url.substr(0,scheme))+"://"+std::string(rest);
}

J *provider_json(const char *name,J *entry,const std::string &active){
    J *item=obj();
    put(item,"name",str(name));
    put(item,"protocol",str(sget(entry,"protocol")));
    put(item,"model",str(sget(entry,"model")));
    put(item,"host",str(safe_origin(sget(entry,"base_url")).c_str()));
    put(item,"base_url",str(public_base_url(sget(entry,"base_url")).c_str()));
    put(item,"has_key",json_object_new_boolean(*sget(entry,"api_key")!=0));
    put(item,"context_window",json_object_new_int(model_context_window(entry)));
    if(J *window=get(entry,"context_window");json_object_is_type(window,json_type_int))put(item,"context_window_setting",copy(window));
    if(*sget(entry,"reasoning_effort"))put(item,"reasoning_effort",str(sget(entry,"reasoning_effort")));
    put(item,"active",json_object_new_boolean(active==name));
    return item;
}

// Who speaks after DeskCode, and what they are asked.
struct MemberRound {
    std::vector<std::string> speakers;  // member ids, in order
    std::string turn_id,diff;
    bool named=false;                   // the user named them
    bool review=false;                  // the user asked them to review diff
};

struct ServeState {
    App &base;
    std::string token;
    int bound_port=0;
    std::mutex mutex;
    int next_id=0;
    long req_seq=0;
    std::map<std::string,std::shared_ptr<SharedSession>> sessions;
    // Serializes changes to settings.json made through the API.
    std::mutex config_mutex;

    // The saved settings as they are now: models added in the terminal while
    // the daemon runs show up without a restart.
    JsonPtr store_now(){
        char path[PATH_MAX];
        if(!path_suffix(path,base.config_dir,"/settings.json")){
            size_t len=0;
            std::unique_ptr<char,decltype(&free)> text(read_bytes(path,524288,&len),free);
            JsonPtr store(text?json_tokener_parse(text.get()):nullptr);
            if(json_object_is_type(get(store.get(),"profiles"),json_type_object))return store;
        }
        return JsonPtr(base.store?copy(base.store):obj());
    }

    // Global mutex held. resume names a saved conversation to continue.
    std::shared_ptr<SharedSession> create_session(J *request,std::string &error,int &status);
    void install_hooks(const std::shared_ptr<SharedSession> &s);
    void run_prompt(SharedSession &s,WorkerCommand &command);
    std::vector<std::string> run_member_round(SharedSession &s,const MemberRound &round);
    int run_discussion(SharedSession &s,const WorkerCommand &command);
    JsonPtr member_config(App &app,const MemberDef &member,std::string &error);
    void run_command(SharedSession &s,WorkerCommand &command);
    void stop_session(const std::shared_ptr<SharedSession> &s);

    void shutdown_all(){
        std::vector<std::shared_ptr<SharedSession>> all;
        {
            std::lock_guard lock(mutex);
            for(auto &[id,s]:sessions)all.push_back(s);
            sessions.clear();
        }
        for(auto &s:all)stop_session(s);
    }
};

std::shared_ptr<SharedSession> ServeState::create_session(J *request,std::string &error,int &status){
    const std::string resume=sget(request,"resume");
    const std::string requested_mode=sget(request,"mode");
    std::string profile=sget(request,"profile");
    if(!resume.empty()){
        for(auto &[sid,other]:sessions){
            std::lock_guard slock(other->mutex);
            if(other->conversation_id==resume){
                error=other->id;
                status=409;
                return nullptr;
            }
        }
    }
    auto s=std::make_shared<SharedSession>();
    s->app=std::make_unique<App>();
    App &app=*s->app;
    snprintf(app.config_dir,sizeof app.config_dir,"%s",base.config_dir);
    JsonPtr store=store_now();
    app.store=copy(store.get());
    J *requested_profile=profile.empty()?nullptr:get(get(store.get(),"profiles"),profile.c_str());
    if(!profile.empty()&&!requested_profile){error=tr("没有这个模型配置。");status=400;app_cleanup(&app);return nullptr;}
    JsonPtr meta;
    if(!resume.empty()){
        meta.reset(history_meta(base,resume));
        if(!meta||bget(meta.get(),"deleted")){error=tr("没有找到这段对话。");status=404;app_cleanup(&app);return nullptr;}
        if(!canonical_directory(sget(meta.get(),"workspace"),app.root)){error=tr("这段对话的工作目录已不存在。");status=409;app_cleanup(&app);return nullptr;}
        if(!s->lock.acquire(app,resume,"serve")){
            error=conversation_busy_text(conversation_user(app,resume));
            status=409;
            app_cleanup(&app);
            return nullptr;
        }
        if(profile.empty())profile=sget(meta.get(),"profile");
    }else{
        const char *cwd=*sget(request,"workspace")?sget(request,"workspace"):sget(request,"cwd");
        const char *target_cwd=*cwd?cwd:base.root;
        if(!canonical_directory(target_cwd,app.root)){
            if(*cwd){error=tr("工作目录不存在。");status=400;app_cleanup(&app);return nullptr;}
            snprintf(app.root,sizeof app.root,"%s",base.root);
        }
    }
    // A saved conversation goes back to its model when that configuration
    // still exists.
    J *chosen=requested_profile?requested_profile:profile.empty()?nullptr:get(get(store.get(),"profiles"),profile.c_str());
    // Otherwise the model set as default now, which may have changed since
    // serve started; but the configuration serve started with stays when the
    // environment (DESK_BASE_URL and the like) overrides it.
    if(!chosen&&!requested_profile){
        const char *active=sget(store.get(),"active_profile");
        J *entry=*active?get(get(store.get(),"profiles"),active):nullptr;
        bool overridden=false;
        for(const char *name:{"DESK_BASE_URL","DESK_MODEL","DESK_API_KEY","DESK_API_TYPE"})
            if(const char *value=env_value(name);value&&*value)overridden=true;
        if(entry&&!(overridden&&!strcmp(active,sget(base.config,"profile"))))chosen=entry;
    }
    app.config=copy(chosen?chosen:base.config);
    if(!resume.empty()&&*sget(meta.get(),"reasoning_effort"))put(app.config,"reasoning_effort",str(sget(meta.get(),"reasoning_effort")));
    s->id="sess-"+std::to_string(++next_id);
    const std::string saved_mode=meta?sget(meta.get(),"approval_mode"):"";
    s->mode=valid_mode_str(requested_mode)?requested_mode
        :valid_mode_str(saved_mode)?saved_mode
        :(base.plan_mode?"plan":base.yes?"full":base.auto_edit?"edit":"ask");
    app.messages=arr();
    app.shell=base.shell;
    app.desktop=base.desktop;
    app.sandbox=base.sandbox;
    s->no_net=bget(request,"no_net")||base.sandbox_no_net;
    app.sandbox_no_net=s->no_net;
    app.notify=base.notify;
    app.max_steps=base.max_steps;
    app.json_output=true;
    app.quiet_human=true;
    app.cancel_requested=&s->turn_cancelled;
    app.state="等待任务";
    apply_mode_str(app,s->mode);
    s->workspace=app.root;
    s->branch=workspace_branch(app.root);
    s->tools=std::make_unique<session_events::ToolTracker>(app);
    if(!resume.empty()){
        s->conversation_id=resume;
        s->saved=true;
        s->title=sget(meta.get(),"title");
        s->updated=json_object_get_double(get(meta.get(),"updated"));
        app.conversation_id=resume;
        json_object_put(app.messages);
        app.messages=history_context(app,resume);
        for(size_t i=0;i<alen(app.messages);i++){
            J *message=at(app.messages,i);
            if(!strcmp(sget(message,"role"),"user")&&*sget(message,"_turn"))s->turn_ids.emplace_back(sget(message,"_turn"));
        }
        JsonPtr record(history_read(app,resume));
        J *invited=get(record.get(),"members");
        for(size_t i=0;i<alen(invited)&&s->members.size()<MEMBER_LIMIT;i++){
            MemberDef member;
            if(member_from_json(at(invited,i),member))s->members.push_back(std::move(member));
        }
        JsonPtr entries(session_events::transcript_entries(get(record.get(),"transcript"),TRANSCRIPT_LIMIT));
        for(size_t i=0;i<alen(entries.get());i++){
            J *entry=copy(at(entries.get(),i));
            if(!strcmp(sget(entry,"role"),"tool"))put(entry,"text",str((std::string("▸ ")+sget(entry,"name")).c_str()));
            s->transcript.emplace_back(entry);
        }
    }else{
        char cid[33];
        id_string(cid);
        s->conversation_id=cid;
        s->title=conversation_title(sget(request,"title"),false);
    }
    publish_progress(*s);
    install_hooks(s);

    s->worker=std::thread([this,s]{
        for(;;){
            WorkerCommand command;
            {
                std::unique_lock lock(s->mutex);
                s->cv.wait(lock,[&]{return s->stop_worker||!s->queue.empty();});
                if(s->stop_worker)break;
                command=std::move(s->queue.front());
                s->queue.pop_front();
                s->running=true;
                s->turn_cancelled.store(false,std::memory_order_relaxed);
                apply_requested_settings(*s);
                s->state=command.kind==WorkerCommand::Prompt?"执行中":command.kind==WorkerCommand::Compact?"正在压缩上下文":"等待任务";
                if(command.kind==WorkerCommand::Prompt)s->tokens=0;
                emit_meta(*s);
            }
            if(command.kind==WorkerCommand::Prompt)run_prompt(*s,command);
            else run_command(*s,command);
        }
    });

    sessions[s->id]=s;
    return s;
}

void ServeState::install_hooks(const std::shared_ptr<SharedSession> &s){
    std::weak_ptr<SharedSession> weak=s;
    App &app=*s->app;
    app.stream_observer=[weak](const std::string &chunk){
        auto sp=weak.lock();if(!sp||chunk.empty())return;
        std::lock_guard lock(sp->mutex);
        JsonPtr ev(obj());
        put(ev.get(),"session_id",str(sp->id.c_str()));
        put(ev.get(),"text",json_object_new_string_len(chunk.data(),static_cast<int>(chunk.size())));
        broadcast_sse(*sp,"chunk",ev.get());
        broadcast_update(*sp,session_events::message_chunk(chunk));
    };
    app.reasoning_observer=[weak](const std::string &chunk){
        auto sp=weak.lock();if(!sp||chunk.empty())return;
        std::lock_guard lock(sp->mutex);
        broadcast_update(*sp,session_events::thought_chunk(chunk));
    };
    app.on_assistant_text=[weak](const char *text,bool streamed){
        auto sp=weak.lock();if(!sp||!text||!*text)return;
        std::lock_guard lock(sp->mutex);
        push_transcript(*sp,transcript_entry("assistant",text));
        JsonPtr ev(obj());
        put(ev.get(),"session_id",str(sp->id.c_str()));
        put(ev.get(),"text",str(text));
        put(ev.get(),"streamed",json_object_new_boolean(streamed));
        broadcast_sse(*sp,"assistant_text",ev.get());
        if(!streamed)broadcast_update(*sp,session_events::message_chunk(text));
    };
    app.on_tool_start=[weak](const char *id,const char *name,J *args){
        auto sp=weak.lock();if(!sp)return;
        std::string arg_txt=args?json_str(args):"{}";
        if(arg_txt.size()>240)arg_txt=arg_txt.substr(0,240)+"...";
        J *update=sp->tools->started(id,name,args);
        std::lock_guard lock(sp->mutex);
        apply_requested_settings(*sp);
        publish_progress(*sp);
        J *entry=transcript_entry("tool",std::string("▸ ")+name+" "+arg_txt);
        put(entry,"tool_call_id",str(id?id:""));
        put(entry,"name",str(name?name:""));
        put(entry,"title",str(sget(update,"title")));
        put(entry,"kind",str(sget(update,"kind")));
        put(entry,"status",str("in_progress"));
        if(!sp->speaker.empty())put(entry,"author",str(sp->speaker.c_str()));
        push_transcript(*sp,entry);
        JsonPtr ev(obj());
        put(ev.get(),"id",str(id?id:""));
        put(ev.get(),"name",str(name?name:""));
        put(ev.get(),"args",str(arg_txt.c_str()));
        broadcast_sse(*sp,"tool_start",ev.get());
        broadcast_update(*sp,update);
        emit_meta(*sp);
    };
    app.on_tool_end=[weak](const char *id,const char *name,J *args,J *result){
        auto sp=weak.lock();if(!sp)return;
        auto updates=sp->tools->finished(id,name,args,result);
        std::lock_guard lock(sp->mutex);
        publish_progress(*sp);
        const bool ok=!tool_failed(result);
        for(auto it=sp->transcript.rbegin();it!=sp->transcript.rend();++it){
            if(strcmp(sget(it->get(),"tool_call_id"),id?id:""))continue;
            put(it->get(),"status",str(ok?"completed":"failed"));
            break;
        }
        JsonPtr ev(obj());
        put(ev.get(),"id",str(id?id:""));
        put(ev.get(),"name",str(name?name:""));
        put(ev.get(),"ok",json_object_new_boolean(ok));
        if(sp->todos)put(ev.get(),"todos",copy(sp->todos.get()));
        broadcast_sse(*sp,"tool_end",ev.get());
        for(auto &update:updates)broadcast_update(*sp,update.release());
        emit_meta(*sp);
    };
    app.subagent_observer=[weak](J *event){
        auto sp=weak.lock();if(!sp)return;
        std::lock_guard lock(sp->mutex);
        JsonPtr ev(copy(event));
        put(ev.get(),"session_id",str(sp->id.c_str()));
        const std::string agent=sget(event,"agent_id");
        if(!sp->subagents.count(agent)){
            sp->subagent_order.push_back(agent);
            if(sp->subagent_order.size()>SUBAGENT_LIMIT){
                sp->subagents.erase(sp->subagent_order.front());
                sp->subagent_order.erase(sp->subagent_order.begin());
            }
        }
        sp->subagents[agent].reset(copy(ev.get()));
        broadcast_sse(*sp,"subagent",ev.get());
    };
    app.approval_hook=[this,weak](const char *title,const char *description,int operation)->int{
        auto sp=weak.lock();if(!sp)return 0;
        std::string rid;
        {
            std::lock_guard glock(mutex);
            rid="perm-"+std::to_string(++req_seq);
        }
        const std::string plain=session_events::strip_ansi(description?description:"");
        const std::string tool=sp->tools->current_name();
        const char *fallback_kind=operation==static_cast<int>(Operation::FileEdit)?"edit":operation==static_cast<int>(Operation::Shell)?"execute":"other";
        std::unique_lock lock(sp->mutex);
        publish_progress(*sp);
        sp->pending_flag=true;
        sp->pending_req_id=rid;
        sp->pending_title=title&&*title?session_events::strip_ansi(title):"Approval required";
        sp->pending_desc=plain;
        sp->pending_decision=-1;
        sp->pending_option.clear();
        sp->pending_feedback.clear();
        JsonPtr ev(obj());
        put(ev.get(),"session_id",str(sp->id.c_str()));
        put(ev.get(),"request_id",str(rid.c_str()));
        put(ev.get(),"title",str(sp->pending_title.c_str()));
        put(ev.get(),"description",str(plain.c_str()));
        put(ev.get(),"tool_call_id",str(sp->tools->current_id().c_str()));
        put(ev.get(),"tool",str(tool.c_str()));
        put(ev.get(),"kind",str(tool.empty()?fallback_kind:session_events::tool_kind(tool)));
        put(ev.get(),"risk",str(session_events::risk_class(tool,operation)));
        put(ev.get(),"preview",str(plain.c_str()));
        put(ev.get(),"options",session_events::permission_options(operation));
        // A member asking names itself, and skipping it answers no.
        std::string asking;
        if(!sp->speaker.empty()){
            put(ev.get(),"author",str(sp->speaker.c_str()));
            for(const auto &member:sp->members)if(member.id==sp->speaker)asking=member.name;
            put(ev.get(),"author_name",str(asking.c_str()));
        }
        sp->pending_event.reset(copy(ev.get()));
        broadcast_sse(*sp,"permission_request",ev.get());
        emit_meta(*sp);
        if(asking.empty())notify_user_event(*sp->app,tr("DeskCode 等待批准"),sp->pending_title.c_str());
        else{
            char heading[256];
            snprintf(heading,sizeof heading,tr("成员 %s 等待批准"),asking.c_str());
            notify_user_event(*sp->app,heading,sp->pending_title.c_str());
        }
        const bool member_asking=!sp->speaker.empty();
        while(!sp->stop_worker&&!app_cancelled(sp->app.get())&&sp->pending_decision<0
              &&!(member_asking&&sp->member_cancel.load(std::memory_order_relaxed))){
            sp->cv.wait_for(lock,std::chrono::milliseconds(100));
        }
        const int decision=sp->pending_decision==1?1:0;
        const std::string option=decision?(sp->pending_option.empty()?"allow":sp->pending_option):"reject";
        const std::string feedback=decision?std::string():sp->pending_feedback;
        sp->pending_flag=false;
        sp->pending_req_id.clear();
        sp->pending_event.reset();
        if(decision&&option=="allow_always"){
            if(operation==static_cast<int>(Operation::Shell))remember_allowed_command(*sp->app,description?description:"");
            else if(operation==static_cast<int>(Operation::FileEdit)&&sp->mode=="ask"){
                sp->mode="edit";
                apply_requested_settings(*sp);
                broadcast_update(*sp,session_events::mode_update("edit"));
            }
        }
        if(!decision&&!feedback.empty()&&!app_cancelled(sp->app.get()))sp->app->approval_feedback=feedback;
        JsonPtr res_ev(obj());
        put(res_ev.get(),"session_id",str(sp->id.c_str()));
        put(res_ev.get(),"request_id",str(rid.c_str()));
        put(res_ev.get(),"allow",json_object_new_boolean(decision==1));
        put(res_ev.get(),"option",str(option.c_str()));
        broadcast_sse(*sp,"permission_resolved",res_ev.get());
        emit_meta(*sp);
        return decision;
    };
}

std::string turns_diff(const std::string &root,const std::vector<std::string> &turns,size_t limit);
std::string review_diff(const std::string &root,const std::string &scope,const std::vector<std::string> &turns);

void ServeState::run_prompt(SharedSession &s,WorkerCommand &command){
    App &app=*s.app;
    // "/name args" runs a custom command, skill or MCP prompt, as typed in
    // the terminal; the worker expands it because MCP prompts need the
    // session's running servers.
    std::string task=command.text,label;
    if(task.size()>1&&task.front()=='/'){
        std::string expanded;
        if(expand_custom_command(app,task,expanded,label)||expand_skill_command(app,task,expanded,label)||mcp_expand_prompt(app,task,expanded,label))task=std::move(expanded);
        else label.clear();
    }
    std::vector<MemberDef> members;
    {
        std::lock_guard lock(s.mutex);
        if(!s.saved){
            // A conversation is saved from its first request, so empty
            // sessions never clutter the history.
            if(s.title.empty())s.title=conversation_title(label.empty()?command.display:label,true);
            if(s.title.empty())s.title=tr("新对话");
            if(s.lock.held()||s.lock.acquire(app,s.conversation_id,"serve")){
                app.conversation_id=s.conversation_id;
                s.saved=save_meta(s);
                if(!s.saved)app.conversation_id.clear();
                else save_members(s);
            }
        }
        s.turn_ids.push_back(command.turn_id);
        members=s.members;
    }
    // Naming members (@name) asks only them; DeskCode works when nobody or
    // @DeskCode is named.
    const Mentions named=parse_mentions(command.display,members);
    int rc=0;
    if(!command.discuss&&(named.members.empty()||named.main)){
        app.next_turn_id=command.turn_id;
        rc=run_task(&app,task.c_str());
        s.tools->clear();
    }else{
        app.turn_id=command.turn_id;
        app.error[0]=0;
        app.task_tokens=0;
        app.turn_usage=TokenUsage{};
        app.plan_submitted=false;
        const size_t start=alen(app.messages);
        J *request=prepare_user_message(&app,task.c_str());
        put(request,"_turn",str(command.turn_id.c_str()));
        add(app.messages,request);
        history_checkpoint(app,start);
        app.state="本轮结束";
        if(command.discuss)rc=run_discussion(s,command);
    }
    std::vector<std::string> sent_back;
    if(!command.discuss&&rc==0&&!s.turn_cancelled.load(std::memory_order_relaxed)){
        // Then the members named, or else those that joined the discussion,
        // as the switches stand now: one turned off meanwhile stays quiet.
        MemberRound round;
        round.speakers=named.members;
        round.turn_id=command.turn_id;
        round.named=!named.members.empty();
        round.review=round.named&&!command.review.empty();
        std::string workspace;
        std::vector<std::string> turns;
        {std::lock_guard lock(s.mutex);workspace=s.workspace;turns=s.turn_ids;}
        round.diff=round.review?review_diff(workspace,command.review,turns):turns_diff(workspace,{command.turn_id},TURN_DIFF_BYTES);
        if(round.speakers.empty()){
            std::lock_guard lock(s.mutex);
            // A reviewer stays quiet about a turn that changed nothing.
            for(const auto &member:s.members)if(member.join&&(!member.review||!round.diff.empty()))round.speakers.push_back(member.id);
        }
        if(!round.speakers.empty())sent_back=run_member_round(s,round);
    }
    // MCP servers start with the first request; publish what they offer.
    JsonPtr servers(arr());
    for(const auto &server:mcp_summaries(app)){
        J *entry=obj();
        put(entry,"name",str(server.name.c_str()));
        put(entry,"tools",json_object_new_int64(static_cast<int64_t>(server.tools)));
        put(entry,"resources",json_object_new_int64(static_cast<int64_t>(server.resources)));
        put(entry,"prompts",json_object_new_int64(static_cast<int64_t>(server.prompts)));
        add(servers.get(),entry);
    }
    std::lock_guard lock(s.mutex);
    s.mcp=std::move(servers);
    s.running=false;
    publish_progress(s);
    s.branch=workspace_branch(s.workspace);
    if(s.saved)save_meta(s);
    const bool was_cancelled=s.turn_cancelled.load(std::memory_order_relaxed)||!strcmp(app.state,"已取消");
    // Stopping while members speak ends the turn as stopped too.
    const char *status=app.plan_submitted&&!was_cancelled?"plan_ready":(rc==0&&!was_cancelled?"completed":(was_cancelled?"cancelled":"failed"));
    JsonPtr done_ev(obj());
    put(done_ev.get(),"session_id",str(s.id.c_str()));
    put(done_ev.get(),"turn_id",str(command.turn_id.c_str()));
    put(done_ev.get(),"status",str(status));
    put(done_ev.get(),"state",str(app.state));
    put(done_ev.get(),"tokens",json_object_new_int64(static_cast<int64_t>(app.task_tokens)));
    if(rc!=0&&*app.error)put(done_ev.get(),"error",str(app.error));
    // A review that asks for changes can send DeskCode back by itself, a
    // bounded number of times; what the user queued meanwhile comes after.
    const bool fixing=!sent_back.empty()&&command.fix_round<FIX_ROUNDS&&!was_cancelled&&!s.stop_worker;
    if(fixing)put(done_ev.get(),"fix_round",json_object_new_int(command.fix_round+1));
    broadcast_sse(s,"turn_done",done_ev.get());
    emit_meta(s);
    if(fixing){
        std::string names;
        for(const auto &name:sent_back)names+=strcmp(language_code(),"en")?"「"+name+"」":(names.empty()?"":", ")+name;
        std::vector<char> line(names.size()+256);
        snprintf(line.data(),line.size(),tr("请按%s的审核意见修改。"),names.c_str());
        char turn[33];
        id_string(turn);
        WorkerCommand next;
        next.text=next.display=line.data();
        next.turn_id=turn;
        next.fix_round=command.fix_round+1;
        enqueue_prompt(s,std::move(next),nullptr,true);
        return;
    }
    notify_user_event(app,rc==0?tr("DeskCode 任务已完成"):tr("DeskCode 任务未完成"),command.display.c_str());
}

// Worker thread: members speak one after another. Each reads the whole
// conversation (members before it included) and, as a reviewer, what
// DeskCode changed this turn. A reply that names another member brings it in
// once per round, so members cannot keep calling each other.
// Worker thread: the model a member speaks with, or why it has none.
JsonPtr ServeState::member_config(App &app,const MemberDef &member,std::string &error){
    JsonPtr store=store_now();
    J *entry=get(get(store.get(),"profiles"),member.profile.c_str());
    // The session's own model works even when it came from the environment
    // rather than a saved configuration.
    JsonPtr config(member.id==MAIN_SEAT?copy(app.config):entry?copy(entry):member.profile==sget(app.config,"profile")?copy(app.config):nullptr);
    App probe{};
    if(!config)error=tr("这位成员用的模型配置已不存在，请在成员设置里换一个。");
    else if(config_valid(&probe,config.get()))error=probe.error;
    return config;
}

// Worker thread: those at the table answer the user's question at the same
// time, each with its own model, then answer each other, and DeskCode closes
// with a conclusion. Nobody changes anything. The whole discussion is one
// entry of the transcript, filled in as it goes; "discussion" events carry
// each step.
int ServeState::run_discussion(SharedSession &s,const WorkerCommand &command){
    App &app=*s.app;
    struct Seat {
        MemberDef member;
        JsonPtr config;
        std::string error;
        std::shared_ptr<std::atomic<bool>> cancel=std::make_shared<std::atomic<bool>>(false);
    };
    MemberDef chair;
    chair.id=MAIN_SEAT;
    chair.name="DeskCode";
    chair.profile=sget(app.config,"profile");
    std::vector<MemberDef> roster;
    {
        std::lock_guard lock(s.mutex);
        for(const auto &id:command.seats){
            if(id==MAIN_SEAT)roster.push_back(chair);
            else for(const auto &member:s.members)if(member.id==id)roster.push_back(member);
        }
    }
    std::vector<Seat> seats;
    for(const auto &member:roster){
        Seat seat;
        seat.member=member;
        seat.config=member_config(app,member,seat.error);
        seats.push_back(std::move(seat));
    }
    JsonPtr record(obj());
    put(record.get(),"role",str("discussion"));
    put(record.get(),"turn_id",str(command.turn_id.c_str()));
    put(record.get(),"rounds",json_object_new_int(command.discuss));
    J *listed=arr(),*statements=arr();
    for(const auto &seat:seats){
        J *item=obj();
        put(item,"id",str(seat.member.id.c_str()));
        put(item,"name",str(seat.member.name.c_str()));
        put(item,"model",str(sget(seat.config.get(),"model")));
        add(listed,item);
    }
    put(record.get(),"members",listed);
    put(record.get(),"statements",statements);
    put(record.get(),"conclusion",str(""));
    put(record.get(),"status",str("running"));
    // Mutex held.
    auto emit=[&](const char *type,J *fields){
        JsonPtr event(fields?fields:obj());
        put(event.get(),"session_id",str(s.id.c_str()));
        put(event.get(),"turn_id",str(command.turn_id.c_str()));
        put(event.get(),"type",str(type));
        broadcast_sse(s,"discussion",event.get());
    };
    auto about=[&](const Seat &seat,int round){
        J *fields=obj();
        put(fields,"round",json_object_new_int(round));
        put(fields,"member_id",str(seat.member.id.c_str()));
        return fields;
    };
    {
        std::lock_guard lock(s.mutex);
        push_transcript(s,json_object_get(record.get()));
        for(const auto &seat:seats)s.seat_cancel[seat.member.id]=seat.cancel;
        app.state="成员发言中";
        s.state=app.state;
        J *start=obj();
        put(start,"rounds",json_object_new_int(command.discuss));
        put(start,"members",copy(listed));
        emit("start",start);
        emit_meta(s);
    }
    size_t spoken=0;
    std::string first_error;
    for(int round=1;round<=command.discuss;round++){
        const size_t notes_start=alen(app.messages);
        const size_t count=seats.size();
        std::vector<J *> entries(count);
        std::vector<std::string> texts(count);
        std::vector<MemberHooks> hooks(count);
        std::vector<MemberTurn> turns(count);
        std::vector<std::unique_ptr<MemberRun>> runs(count);
        std::vector<MemberReply> replies(count);
        {
            std::lock_guard lock(s.mutex);
            if(app_cancelled(app))break;
            for(size_t i=0;i<count;i++){
                seats[i].cancel->store(false,std::memory_order_relaxed);
                J *entry=about(seats[i],round);
                put(entry,"name",str(seats[i].member.name.c_str()));
                put(entry,"text",str(""));
                put(entry,"status",str("speaking"));
                add(statements,entry);
                entries[i]=entry;
            }
            J *fields=obj();
            put(fields,"round",json_object_new_int(round));
            emit("round",fields);
        }
        char reason[1024];
        if(round==1)snprintf(reason,sizeof reason,"%s",tr("讨论开始。请独立给出你的看法：先说结论，再说理由和最担心的风险，尽量简短。其他成员正在同时发言，你现在看不到他们的内容。"));
        else snprintf(reason,sizeof reason,tr("讨论进入第 %d 轮。其他成员之前的发言都在上面。请直接回应他们：同意什么、不同意什么、为什么；看法有变化就明说。不要重复说过的内容，尽量简短。"),round);
        // Everything that reads the conversation happens here, before the
        // threads start; they touch only their own App.
        for(size_t i=0;i<count;i++){
            if(!seats[i].error.empty())continue;
            hooks[i].text=[&,i,round](const std::string &chunk){
                if(chunk.empty())return;
                std::lock_guard lock(s.mutex);
                texts[i]+=chunk;
                put(entries[i],"text",str(texts[i].c_str()));
                J *fields=about(seats[i],round);
                put(fields,"text",json_object_new_string_len(chunk.data(),static_cast<int>(chunk.size())));
                emit("text",fields);
            };
            hooks[i].tool_start=[&,i,round](const char *,const char *name,J *args){
                const std::string title=session_events::tool_title(name,args);
                std::lock_guard lock(s.mutex);
                // What it said on the way to a tool is not its answer.
                texts[i].clear();
                put(entries[i],"text",str(""));
                put(entries[i],"activity",str(title.c_str()));
                J *fields=about(seats[i],round);
                put(fields,"activity",str(title.c_str()));
                emit("activity",fields);
            };
            turns[i].member=seats[i].member;
            turns[i].config=seats[i].config.get();
            turns[i].roster=roster;
            turns[i].reason=reason;
            turns[i].discuss=true;
            turns[i].hooks=&hooks[i];
            runs[i]=std::make_unique<MemberRun>(app,turns[i],seats[i].cancel.get());
        }
        auto speak=[&](size_t i){
            MemberReply reply;
            if(!runs[i])reply.error=seats[i].error;
            else try{reply=runs[i]->run();}catch(const std::exception &e){reply.error=e.what();}
            std::lock_guard lock(s.mutex);
            const char *status=reply.ok?"done":reply.cancelled?"skipped":"failed";
            put(entries[i],"status",str(status));
            if(reply.ok)put(entries[i],"text",str(reply.text.c_str()));
            json_object_object_del(entries[i],"activity");
            J *fields=about(seats[i],round);
            put(fields,"status",str(status));
            if(reply.ok)put(fields,"text",str(reply.text.c_str()));
            if(!reply.ok&&!reply.cancelled){
                put(entries[i],"error",str(reply.error.c_str()));
                put(fields,"error",str(reply.error.c_str()));
                if(first_error.empty())first_error=reply.error;
            }
            emit("done",fields);
            replies[i]=std::move(reply);
        };
        std::vector<std::thread> threads;
        for(size_t i=0;i<count;i++){
            try{threads.emplace_back(speak,i);}
            catch(const std::system_error &){speak(i);}
        }
        for(auto &thread:threads)thread.join();
        {
            std::lock_guard lock(s.mutex);
            for(size_t i=0;i<count;i++){
                if(seats[i].member.id==MAIN_SEAT){
                    app.turn_usage.add(replies[i].usage);
                    app.session_usage.add(replies[i].usage);
                    app.task_tokens+=replies[i].usage.total();
                }else{
                    TokenUsage &spent=s.member_usage[seats[i].member.id];
                    spent.add(replies[i].usage);
                    if(seats[i].config&&spent.priced)s.member_cost[seats[i].member.id]=usage_cost_label(seats[i].config.get(),spent.cost);
                }
            }
            publish_progress(s);
            emit_meta(s);
        }
        for(size_t i=0;i<count;i++)if(replies[i].ok){
            add(app.messages,discussion_note(seats[i].member,replies[i],round));
            spoken++;
        }
        if(alen(app.messages)>notes_start)history_checkpoint(app,notes_start);
        if(!spoken)break;
    }
    int rc=0;
    if(!app_cancelled(app)&&!spoken){
        seterr(&app,first_error.empty()?tr("没有人给出发言，讨论结束。"):first_error.c_str());
        rc=1;
    }else if(!app_cancelled(app)){
        MemberDef speaker=chair;
        speaker.permission="chat";
        std::string text;
        MemberHooks hooks;
        hooks.text=[&](const std::string &chunk){
            if(chunk.empty())return;
            std::lock_guard lock(s.mutex);
            text+=chunk;
            put(record.get(),"conclusion",str(text.c_str()));
            J *fields=obj();
            put(fields,"text",json_object_new_string_len(chunk.data(),static_cast<int>(chunk.size())));
            emit("conclusion",fields);
        };
        MemberTurn turn;
        turn.member=speaker;
        turn.config=app.config;
        turn.roster=roster;
        turn.reason=tr("请你收尾这次讨论。按这个结构回答，每部分用 Markdown 三级标题：「结论」用一两句话；「共识」；「分歧」，没有就写没有；「下一步」按顺序列出要做的事。不要逐条复述每个人的发言，也不要现在动手。");
        turn.discuss=true;
        turn.hooks=&hooks;
        s.member_cancel.store(false,std::memory_order_relaxed);
        {
            std::lock_guard lock(s.mutex);
            if(app_cancelled(app))s.member_cancel.store(true,std::memory_order_relaxed);
            emit("concluding",nullptr);
        }
        const MemberReply reply=run_member_turn(app,turn,&s.member_cancel);
        app.turn_usage.add(reply.usage);
        app.session_usage.add(reply.usage);
        app.task_tokens+=reply.usage.total();
        if(reply.ok){
            const size_t start=alen(app.messages);
            J *said=obj();
            put(said,"role",str("assistant"));
            put(said,"content",str(reply.text.c_str()));
            put(said,"_conclusion",json_object_new_boolean(1));
            add(app.messages,said);
            history_checkpoint(app,start);
            std::lock_guard lock(s.mutex);
            put(record.get(),"conclusion",str(reply.text.c_str()));
        }else if(!reply.cancelled){
            seterr(&app,reply.error.c_str());
            rc=1;
        }
    }
    {
        std::lock_guard lock(s.mutex);
        s.seat_cancel.clear();
        const bool stopped=app_cancelled(app)||s.member_cancel.load(std::memory_order_relaxed);
        const char *status=stopped?"cancelled":rc?"failed":"done";
        put(record.get(),"status",str(status));
        J *fields=obj();
        put(fields,"status",str(status));
        put(fields,"conclusion",str(sget(record.get(),"conclusion")));
        emit("end",fields);
        // Other threads copy the transcript under this lock.
        record.reset();
        app.state=app_cancelled(app)?"已取消":"本轮结束";
        s.member_cancel.store(false,std::memory_order_relaxed);
        publish_progress(s);
        emit_meta(s);
    }
    return rc;
}

// Returns the reviewers that asked for changes and may send DeskCode back.
std::vector<std::string> ServeState::run_member_round(SharedSession &s,const MemberRound &round){
    App &app=*s.app;
    const size_t notes_start=alen(app.messages);
    std::vector<std::string> sent_back;
    std::map<std::string,std::string> reasons;
    // Members asked by name speak whatever their switch says.
    std::set<std::string> asked;
    for(const auto &id:round.speakers){
        reasons[id]=round.review?tr("请审核上面列出的改动。"):round.named?tr("用户点名请你回答。"):tr("你开启了加入讨论：请就本轮内容发表意见；没有需要补充的，就简短说明。");
        if(round.named)asked.insert(id);
    }
    {
        std::lock_guard lock(s.mutex);
        s.round_queue.assign(round.speakers.begin(),round.speakers.end());
        app.state="成员发言中";
        emit_meta(s);
    }
    bool followed=false;
    for(;;){
        MemberDef member;
        std::vector<MemberDef> roster;
        bool found=false;
        {
            std::lock_guard lock(s.mutex);
            if(s.round_queue.empty()||app_cancelled(app))break;
            const std::string id=s.round_queue.front();
            s.round_queue.pop_front();
            for(const auto &candidate:s.members)
                if(candidate.id==id&&(candidate.join||asked.contains(id))){member=candidate;found=true;}
            roster=s.members;
            if(found){
                s.speaker=id;
                s.member_cancel.store(false,std::memory_order_relaxed);
                s.state=app.state;
            }
            emit_meta(s);
        }
        if(!found)continue;
        MemberReply reply;
        const JsonPtr config=member_config(app,member,reply.error);
        if(reply.error.empty()){
            MemberTurn turn;
            turn.member=member;
            turn.config=config.get();
            turn.roster=roster;
            turn.diff=round.diff;
            turn.review=round.review||(member.review&&!asked.contains(member.id)&&!round.diff.empty());
            turn.reason=turn.review&&!round.review?tr("请审核 DeskCode 本轮的改动。"):reasons.count(member.id)?reasons[member.id]:tr("请发言。");
            if(round.review&&round.diff.empty())reply.error=tr("没有可以审核的改动。");
            else reply=run_member_turn(app,turn,&s.member_cancel);
        }
        s.tools->clear();
        {
            std::lock_guard lock(s.mutex);
            s.speaker.clear();
            // Members may bill in another currency, so their cost stays apart.
            TokenUsage &spent=s.member_usage[member.id];
            spent.add(reply.usage);
            if(config&&spent.priced)s.member_cost[member.id]=usage_cost_label(config.get(),spent.cost);
            if(reply.ok){
                J *said=transcript_entry("assistant",reply.text);
                put(said,"author",str(member.id.c_str()));
                put(said,"author_name",str(member.name.c_str()));
                if(!reply.verdict.empty())put(said,"verdict",str(reply.verdict.c_str()));
                push_transcript(s,said);
            }
            JsonPtr ev(obj());
            put(ev.get(),"session_id",str(s.id.c_str()));
            put(ev.get(),"turn_id",str(round.turn_id.c_str()));
            put(ev.get(),"member_id",str(member.id.c_str()));
            put(ev.get(),"name",str(member.name.c_str()));
            put(ev.get(),"status",str(reply.ok?"done":reply.cancelled?"skipped":"failed"));
            if(!reply.ok&&!reply.cancelled)put(ev.get(),"error",str(reply.error.c_str()));
            if(!reply.verdict.empty())put(ev.get(),"verdict",str(reply.verdict.c_str()));
            broadcast_sse(s,"member_turn",ev.get());
            emit_meta(s);
        }
        if(!reply.ok)continue;
        add(app.messages,member_note(member,reply));
        if(reply.verdict=="changes"&&member.autofix)sent_back.push_back(member.name);
        if(followed)continue;
        const Mentions in_reply=parse_mentions(reply.text,roster);
        std::lock_guard lock(s.mutex);
        for(const auto &id:in_reply.members){
            if(id==member.id||std::find(s.round_queue.begin(),s.round_queue.end(),id)!=s.round_queue.end())continue;
            s.round_queue.push_back(id);
            asked.insert(id);
            char reason[256];
            snprintf(reason,sizeof reason,tr("%s 在发言中点名了你，请回应。"),member.name.c_str());
            reasons[id]=reason;
            followed=true;
            emit_meta(s);
            break;
        }
    }
    {
        std::lock_guard lock(s.mutex);
        s.round_queue.clear();
        s.speaker.clear();
        app.state=app_cancelled(app)?"已取消":"本轮结束";
        emit_meta(s);
    }
    if(alen(app.messages)>notes_start)history_checkpoint(app,notes_start);
    return sent_back;
}

void ServeState::run_command(SharedSession &s,WorkerCommand &command){
    App &app=*s.app;
    int code=200;
    JsonPtr body(obj());
    bool reset_view=false;
    auto fail=[&](int status,const char *message){code=status;body.reset(err(message));};
    app.error[0]=0;
    if(command.kind==WorkerCommand::Compact){
        std::string summary;
        if(!compact_conversation(app,summary))fail(422,*app.error?app.error:tr("无法压缩上下文。"));
        else{
            if(s.saved)history_checkpoint(app,alen(app.messages));
            app.context_percent=-1;
            put(body.get(),"ok",json_object_new_boolean(1));
            put(body.get(),"summary",str(summary.c_str()));
            std::lock_guard lock(s.mutex);
            J *entry=transcript_entry("system",summary);
            put(entry,"kind",str("compaction"));
            push_transcript(s,entry);
            JsonPtr ev(obj());
            put(ev.get(),"session_id",str(s.id.c_str()));
            put(ev.get(),"summary",str(summary.c_str()));
            broadcast_sse(s,"context_compacted",ev.get());
        }
    }else if(command.kind==WorkerCommand::Rewind){
        std::vector<std::string> later;
        std::string request;
        for(size_t i=0;i<alen(app.messages);i++){
            J *message=at(app.messages,i);
            if(strcmp(sget(message,"role"),"user")||!*sget(message,"_turn"))continue;
            if(later.empty()&&command.turn_id!=sget(message,"_turn"))continue;
            if(later.empty())request=user_message_text(message);
            later.emplace_back(sget(message,"_turn"));
        }
        std::string summary;
        if(!s.saved)fail(409,tr("只有已保存的对话可以回退。"));
        else if(later.empty())fail(404,tr("没有找到该轮次；更早的内容可能已压缩进摘要。"));
        else if(command.files&&!undo_turns(app,later,summary))fail(409,*app.error?app.error:summary.c_str());
        else if(!history_rewind(app,command.turn_id))fail(500,command.files?tr("文件已回退，但无法改写对话记录。"):tr("无法改写对话记录，对话未回退。"));
        else{
            app.context_percent=-1;
            put(body.get(),"ok",json_object_new_boolean(1));
            put(body.get(),"prompt",str(request.c_str()));
            put(body.get(),"removed_turns",json_object_new_int64(static_cast<int64_t>(later.size())));
            if(!summary.empty())put(body.get(),"files_summary",str(summary.c_str()));
            JsonPtr record(history_read(app,s.conversation_id));
            JsonPtr entries(session_events::transcript_entries(get(record.get(),"transcript"),TRANSCRIPT_LIMIT));
            std::lock_guard lock(s.mutex);
            s.transcript.clear();
            for(size_t i=0;i<alen(entries.get());i++){
                J *entry=copy(at(entries.get(),i));
                if(!strcmp(sget(entry,"role"),"tool"))put(entry,"text",str((std::string("▸ ")+sget(entry,"name")).c_str()));
                s.transcript.emplace_back(entry);
            }
            std::erase_if(s.turn_ids,[&](const std::string &turn){return std::find(later.begin(),later.end(),turn)!=later.end();});
            reset_view=true;
        }
    }else if(command.kind==WorkerCommand::Model){
        JsonPtr store=store_now();
        J *entry=get(get(store.get(),"profiles"),command.text.c_str());
        JsonPtr candidate(entry?copy(entry):nullptr);
        if(!candidate)fail(404,tr("没有这个模型配置。"));
        else if(config_valid(&app,candidate.get()))fail(400,app.error);
        else{
            desktop_clear(&app);
            const bool changed=!same_model(app.config,candidate.get());
            json_object_put(app.config);
            app.config=candidate.release();
            app.config_revision++;
            // The conversation goes on with the new model, which sees it all.
            if(changed)carry_context(app);
            if(s.saved)history_checkpoint(app,alen(app.messages));
            put(body.get(),"ok",json_object_new_boolean(1));
            put(body.get(),"model",str(sget(app.config,"model")));
            put(body.get(),"profile",str(sget(app.config,"profile")));
            put(body.get(),"context_reset",json_object_new_boolean(0));
        }
    }
    {
        std::lock_guard lock(s.mutex);
        s.running=false;
        publish_progress(s);
        if(code==200&&s.saved)save_meta(s);
        if(reset_view){
            JsonPtr snap(session_snapshot_json(s));
            put(snap.get(),"session_id",str(s.id.c_str()));
            broadcast_sse(s,"snapshot",snap.get());
        }
        emit_meta(s);
    }
    if(command.result)command.result->finish(code,body.release());
}

void ServeState::stop_session(const std::shared_ptr<SharedSession> &s){
    s->turn_cancelled.store(true,std::memory_order_relaxed);
    {
        std::lock_guard lock(s->mutex);
        s->stop_worker=true;
        s->pending_decision=0;
        // Whoever is speaking stops too, so closing does not wait for them.
        s->member_cancel.store(true,std::memory_order_relaxed);
        for(auto &seat:s->seat_cancel)seat.second->store(true,std::memory_order_relaxed);
        for(auto &command:s->queue)if(command.result){
            command.result->finish(409,err(tr("会话已关闭。")));
        }
        s->queue.clear();
        JsonPtr ev(obj());
        put(ev.get(),"session_id",str(s->id.c_str()));
        broadcast_sse(*s,"session_closed",ev.get());
        for(auto &sub:s->subscribers){
            std::lock_guard slock(sub->mutex);
            sub->closed=true;
            sub->cv.notify_all();
        }
        s->cv.notify_all();
    }
    if(s->worker.joinable())s->worker.join();
    app_cleanup(s->app.get());
    s->lock.release();
}

struct HttpReq {
    std::string method,path,query,body;
    std::map<std::string,std::string> headers;
};

// Prompts may carry images, so bodies are larger than plain JSON needs.
constexpr size_t BODY_LIMIT=24*1024*1024;

bool read_http_request(SockFd fd,HttpReq &req){
    std::string buf;
    size_t hdr_end=std::string::npos;
    const double deadline=monotime()+10.0;
    while(monotime()<deadline&&(hdr_end=buf.find("\r\n\r\n"))==std::string::npos){
#ifdef _WIN32
        fd_set rfds;FD_ZERO(&rfds);FD_SET(fd,&rfds);
        timeval tv{0,200000};
        if(select(0,&rfds,nullptr,nullptr,&tv)<=0)continue;
        char chunk[4096];
        int n=recv(fd,chunk,sizeof chunk,0);
#else
        pollfd pfd{fd,POLLIN,0};
        if(poll(&pfd,1,200)<=0)continue;
        char chunk[4096];
        ssize_t n=recv(fd,chunk,sizeof chunk,0);
#endif
        if(n<=0)return false;
        buf.append(chunk,static_cast<size_t>(n));
        if(buf.size()>1048576)return false;
    }
    if(hdr_end==std::string::npos)return false;
    std::string_view head(buf.data(),hdr_end);
    auto line_end=head.find("\r\n");
    std::string_view req_line=line_end==std::string_view::npos?head:head.substr(0,line_end);
    auto sp1=req_line.find(' '),sp2=sp1==std::string_view::npos?std::string_view::npos:req_line.find(' ',sp1+1);
    if(sp1==std::string_view::npos||sp2==std::string_view::npos)return false;
    req.method.assign(req_line.substr(0,sp1));
    std::string_view target=req_line.substr(sp1+1,sp2-sp1-1);
    auto qpos=target.find('?');
    req.path.assign(qpos==std::string_view::npos?target:target.substr(0,qpos));
    if(qpos!=std::string_view::npos)req.query.assign(target.substr(qpos+1));

    size_t pos=line_end==std::string_view::npos?head.size():line_end+2;
    while(pos<head.size()){
        auto nl=head.find("\r\n",pos);
        std::string_view ln=nl==std::string_view::npos?head.substr(pos):head.substr(pos,nl-pos);
        auto col=ln.find(':');
        if(col!=std::string_view::npos){
            std::string k(ln.substr(0,col));
            for(char &c:k)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            std::string_view v=ln.substr(col+1);
            while(!v.empty()&&(v.front()==' '||v.front()=='\t'))v.remove_prefix(1);
            req.headers[k]=std::string(v);
        }
        if(nl==std::string_view::npos)break;
        pos=nl+2;
    }
    size_t clen=0;
    if(auto it=req.headers.find("content-length");it!=req.headers.end()){
        long long parsed=strtoll(it->second.c_str(),nullptr,10);
        if(parsed<0||static_cast<unsigned long long>(parsed)>BODY_LIMIT)return false;
        clen=static_cast<size_t>(parsed);
    }
    req.body.assign(buf.data()+hdr_end+4,buf.size()-(hdr_end+4));
    const double body_deadline=monotime()+30.0;
    while(req.body.size()<clen&&monotime()<body_deadline){
#ifdef _WIN32
        fd_set rfds;FD_ZERO(&rfds);FD_SET(fd,&rfds);
        timeval tv{0,200000};
        if(select(0,&rfds,nullptr,nullptr,&tv)<=0)continue;
        char chunk[65536];
        int n=recv(fd,chunk,static_cast<int>((std::min)(sizeof chunk,clen-req.body.size())),0);
#else
        pollfd pfd{fd,POLLIN,0};
        if(poll(&pfd,1,200)<=0)continue;
        char chunk[65536];
        ssize_t n=recv(fd,chunk,std::min(sizeof chunk,clen-req.body.size()),0);
#endif
        if(n<=0)return false;
        req.body.append(chunk,static_cast<size_t>(n));
    }
    if(req.body.size()>clen)req.body.resize(clen);
    return req.body.size()==clen;
}

void send_json(SockFd fd,int status,const char *reason,J *body){
    std::string payload=json_str(body);
    char hdr[256];
    snprintf(hdr,sizeof hdr,"HTTP/1.1 %d %s\r\nContent-Type: application/json; charset=utf-8\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n",status,reason,payload.size());
    send_all(fd,hdr);
    send_all(fd,payload);
}
const char *status_reason(int status){
    switch(status){
    case 200:return "OK";
    case 201:return "Created";
    case 202:return "Accepted";
    case 400:return "Bad Request";
    case 401:return "Unauthorized";
    case 403:return "Forbidden";
    case 404:return "Not Found";
    case 409:return "Conflict";
    case 413:return "Payload Too Large";
    case 422:return "Unprocessable Entity";
    case 429:return "Too Many Requests";
    case 504:return "Gateway Timeout";
    default:return status>=500?"Internal Server Error":"OK";
    }
}
void reply(SockFd fd,int status,J *body){
    send_json(fd,status,status_reason(status),body);
    close_socket(fd);
}
void reply_error(SockFd fd,int status,const char *message){
    JsonPtr e(err(message));
    reply(fd,status,e.get());
}

std::string query_value(std::string_view qs,std::string_view key){
    while(!qs.empty()){
        auto amp=qs.find('&');
        std::string_view kv=amp==std::string_view::npos?qs:qs.substr(0,amp);
        auto eq=kv.find('=');
        if(eq!=std::string_view::npos&&kv.substr(0,eq)==key)return std::string(kv.substr(eq+1));
        if(amp==std::string_view::npos)break;
        qs.remove_prefix(amp+1);
    }
    return {};
}
std::string query_text(const HttpReq &req,std::string_view key){return url_decode(query_value(req.query,key));}

// Without a token the daemon trusts anything that reaches loopback, so the
// Host header must name loopback too: a page that rebinds its own domain to
// 127.0.0.1 is same-origin to the browser but still sends its domain here.
// Clients that send no Host header at all are not browsers.
bool loopback_host(const HttpReq &req,int port){
    auto it=req.headers.find("host");
    if(it==req.headers.end())return true;
    std::string host=it->second;
    while(!host.empty()&&(host.back()==' '||host.back()=='\t'))host.pop_back();
    for(char &c:host)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const std::string suffix=":"+std::to_string(port);
    for(const char *name:{"127.0.0.1","localhost","[::1]"})
        if(host==name+suffix)return true;
    return false;
}

bool check_auth_and_origin(ServeState &st,const HttpReq &req){
    if(!st.token.empty()){
        std::string provided;
        if(auto it=req.headers.find("authorization");it!=req.headers.end()&&it->second.starts_with("Bearer "))
            provided=it->second.substr(7);
        else provided=query_value(req.query,"token");
        if(provided.size()!=st.token.size())return false;
        unsigned char diff=0;
        for(size_t i=0;i<st.token.size();i++)diff|=static_cast<unsigned char>(provided[i]^st.token[i]);
        if(diff!=0)return false;
    }else if(req.method!="GET"){
        if(auto it=req.headers.find("origin");it!=req.headers.end()){
            const std::string &orig=it->second;
            const std::string p1="http://127.0.0.1:"+std::to_string(st.bound_port);
            const std::string p2="http://localhost:"+std::to_string(st.bound_port);
            if(orig!=p1&&orig!=p2)return false;
        }
    }
    return true;
}

JsonPtr parse_body(const HttpReq &req){
    JsonPtr body(req.body.empty()?obj():json_tokener_parse(req.body.c_str()));
    if(!json_object_is_type(body.get(),json_type_object))return {};
    return body;
}

// Hand a command to the session's worker and wait for its answer. Commands
// need an idle session: a running turn answers 409.
void run_on_worker(SockFd cfd,SharedSession &sess,WorkerCommand command,double wait_seconds){
    auto result=std::make_shared<CommandResult>();
    command.result=result;
    bool busy=false;
    {
        std::lock_guard slock(sess.mutex);
        busy=sess.running||!sess.queue.empty()||sess.stop_worker;
        if(!busy){
            sess.queue.push_back(std::move(command));
            sess.cv.notify_all();
        }
    }
    if(busy){reply_error(cfd,409,tr("会话正在执行任务，请等待完成或停止后再试。"));return;}
    std::unique_lock lock(result->mutex);
    if(!result->cv.wait_for(lock,std::chrono::duration<double>(wait_seconds),[&]{return result->done;})){
        lock.unlock();
        JsonPtr pending(obj());
        put(pending.get(),"accepted",json_object_new_boolean(1));
        put(pending.get(),"pending",json_object_new_boolean(1));
        reply(cfd,202,pending.get());
        return;
    }
    JsonPtr body(result->body?copy(result->body.get()):obj());
    const int status=result->status;
    lock.unlock();
    reply(cfd,status,body.get());
}

// Files changed by this session's turns, from the checkpoint journal: each
// file's state before its first change in the session against now.
struct SessionChange {
    std::string path;
    bool existed=false;
    std::string backup;
};
std::vector<SessionChange> session_changes(const std::string &root,const std::vector<std::string> &turns){
    std::vector<SessionChange> changes;
    JsonPtr journal(undo_journal(root.c_str()));
    J *entries=get(journal.get(),"turns");
    std::set<std::string> wanted(turns.begin(),turns.end()),seen;
    for(size_t i=0;i<alen(entries);i++){
        J *turn=at(entries,i);
        if(!wanted.contains(sget(turn,"id")))continue;
        J *files=get(turn,"files");
        for(size_t k=0;k<alen(files);k++){
            J *file=at(files,k);
            const std::string path=sget(file,"path");
            if(path.empty()||!seen.insert(path).second)continue;
            changes.push_back({path,bget(file,"existed"),sget(file,"backup")});
        }
    }
    return changes;
}
J *change_json(const std::string &root,const SessionChange &change,bool with_diff){
    using session_events::read_file_text;
    const auto before=change.existed&&!change.backup.empty()
        ?read_file_text(root+"/.desk-agent/backups/"+change.backup,EDIT_FILE_LIMIT):session_events::FileText{};
    const auto after=read_file_text(root+"/"+change.path,EDIT_FILE_LIMIT);
    J *entry=obj();
    put(entry,"path",str(change.path.c_str()));
    put(entry,"status",str(!change.existed?(after.exists?"added":"unchanged"):after.exists?"modified":"deleted"));
    const bool text=(before.shown||!change.existed)&&(after.shown||!after.exists);
    put(entry,"binary",json_object_new_boolean(!text));
    if(text){
        const auto stat=session_events::diff_stat(before.text,after.text);
        put(entry,"added",json_object_new_int64(static_cast<int64_t>(stat.added)));
        put(entry,"removed",json_object_new_int64(static_cast<int64_t>(stat.removed)));
        if(with_diff){
            bool truncated=false;
            put(entry,"diff",str(session_events::unified_diff(before.text,after.text,change.path,change.existed,after.exists,3,524288,&truncated).c_str()));
            if(truncated)put(entry,"truncated",json_object_new_boolean(1));
        }
    }
    return entry;
}

// Unified diffs of several files within limit bytes; files left out are
// named, so a member with tools can read them itself.
struct DiffText {
    size_t limit;
    std::string text,left_out;
    size_t omitted=0;
    void add(const std::string &path,const std::string &diff){
        if(diff.empty())return;
        if(text.size()+diff.size()<=limit){text+=diff;return;}
        if(text.empty())text=session_events::clip(diff,limit)+"\n";
        else if(omitted++<20)left_out+=(left_out.empty()?"":", ")+path;
    }
    std::string finish(){
        if(omitted){
            std::vector<char> line(left_out.size()+256);
            snprintf(line.data(),line.size(),tr("（还有 %zu 个文件的改动没有列出：%s）"),omitted,left_out.c_str());
            text+=std::string(line.data())+"\n";
        }
        return std::move(text);
    }
};
// What these turns changed, for members looking at it.
std::string turns_diff(const std::string &root,const std::vector<std::string> &turns,size_t limit){
    DiffText out{limit,{},{},0};
    for(const auto &change:session_changes(root,turns)){
        JsonPtr entry(change_json(root,change,true));
        out.add(change.path,sget(entry.get(),"diff"));
    }
    return out.finish();
}

// Uncommitted work in the session's repository. Hooks, fsmonitor and the
// optional index refresh are off; a repository whose config would run
// programs anyway (filters, textconv) is not read at all.
J *git_state(const std::string &root,const std::string &path){
    JsonPtr out(obj());
    if(git_config_runs_programs(root.c_str())){
        put(out.get(),"available",json_object_new_boolean(0));
        put(out.get(),"reason",str(tr("仓库配置会运行外部程序（如 filter、textconv 或 fsmonitor），为安全起见不读取 Git 状态。")));
        return out.release();
    }
    const std::vector<std::string> safe={"--no-optional-locks","-c","core.fsmonitor=false","-c","core.hooksPath=/dev/null","-c","core.quotePath=false","-c","color.ui=false"};
    auto git=[&](std::vector<std::string> args,std::string &output){
        args.insert(args.begin(),safe.begin(),safe.end());
        return git_command(root,args,output);
    };
    std::string text;
    if(git({"rev-parse","--show-toplevel"},text)!=0){
        put(out.get(),"available",json_object_new_boolean(0));
        put(out.get(),"reason",str(tr("工作目录不在 Git 仓库中。")));
        return out.release();
    }
    while(!text.empty()&&(text.back()=='\n'||text.back()=='\r'))text.pop_back();
    const std::string toplevel=text;
    put(out.get(),"available",json_object_new_boolean(1));
    put(out.get(),"toplevel",str(toplevel.c_str()));
    if(git({"rev-parse","--abbrev-ref","HEAD"},text)==0){
        while(!text.empty()&&(text.back()=='\n'||text.back()=='\r'))text.pop_back();
        put(out.get(),"branch",str(text.c_str()));
    }
    if(!path.empty()){
        if(path.find("..")!=std::string::npos||path.starts_with("/")||path.starts_with("-")){
            put(out.get(),"error",str(tr("路径无效。")));
            return out.release();
        }
        // Listed paths are relative to the repository root, which may be
        // above the workspace; literal so that * and ? match themselves.
        const std::string spec=":(top,literal)"+path;
        std::string diff,staged;
        git({"diff","--no-ext-diff","--no-textconv","--",spec},diff);
        git({"diff","--cached","--no-ext-diff","--no-textconv","--",spec},staged);
        if(diff.empty()&&staged.empty()){
            // Untracked: the whole file is new.
            const auto file=session_events::read_file_text(toplevel+"/"+path,EDIT_FILE_LIMIT);
            if(file.shown)diff=session_events::unified_diff("",file.text,path,false,true);
        }
        put(out.get(),"path",str(path.c_str()));
        put(out.get(),"diff",str(diff.c_str()));
        put(out.get(),"staged_diff",str(staged.c_str()));
        return out.release();
    }
    J *files=arr();
    std::map<std::string,std::pair<long,long>> counts;
    for(const bool cached:{false,true}){
        std::string numstat;
        std::vector<std::string> args={"diff","--no-ext-diff","--no-textconv","--numstat","-z"};
        if(cached)args.insert(args.begin()+1,"--cached");
        if(git(args,numstat)!=0)continue;
        for(size_t pos=0;pos<numstat.size();){
            const size_t end=numstat.find('\0',pos);
            if(end==std::string::npos)break;
            std::string_view line(numstat.data()+pos,end-pos);
            pos=end+1;
            const size_t t1=line.find('\t'),t2=t1==std::string_view::npos?t1:line.find('\t',t1+1);
            if(t2==std::string_view::npos)continue;
            std::string name(line.substr(t2+1));
            if(name.empty()){
                // Renames: "added\tremoved\t\0old\0new\0".
                const size_t old_end=numstat.find('\0',pos);
                if(old_end==std::string::npos)break;
                const size_t new_end=numstat.find('\0',old_end+1);
                if(new_end==std::string::npos)break;
                name=numstat.substr(old_end+1,new_end-old_end-1);
                pos=new_end+1;
            }
            auto &entry=counts[name];
            entry.first+=line.substr(0,t1)=="-"?0:strtol(std::string(line.substr(0,t1)).c_str(),nullptr,10);
            entry.second+=line.substr(t1+1,t2-t1-1)=="-"?0:strtol(std::string(line.substr(t1+1,t2-t1-1)).c_str(),nullptr,10);
        }
    }
    std::string status;
    if(git({"status","--porcelain=v1","-z","--untracked-files=normal"},status)==0){
        for(size_t pos=0;pos<status.size()&&alen(files)<2000;){
            const size_t end=status.find('\0',pos);
            if(end==std::string::npos||end-pos<4)break;
            std::string_view line(status.data()+pos,end-pos);
            pos=end+1;
            const char index=line[0],worktree=line[1];
            const std::string name(line.substr(3));
            J *entry=obj();
            put(entry,"path",str(name.c_str()));
            put(entry,"index",json_object_new_string_len(&index,1));
            put(entry,"worktree",json_object_new_string_len(&worktree,1));
            if(index=='R'||index=='C'){
                const size_t from_end=status.find('\0',pos);
                if(from_end!=std::string::npos){
                    put(entry,"from",str(status.substr(pos,from_end-pos).c_str()));
                    pos=from_end+1;
                }
            }
            if(auto found=counts.find(name);found!=counts.end()){
                put(entry,"added",json_object_new_int64(found->second.first));
                put(entry,"removed",json_object_new_int64(found->second.second));
            }
            add(files,entry);
        }
    }
    put(out.get(),"files",files);
    return out.release();
}

// What a review looks at: the repository's uncommitted work, everything this
// conversation changed, or one turn.
std::string review_diff(const std::string &root,const std::string &scope,const std::vector<std::string> &turns){
    if(scope=="session")return turns_diff(root,turns,REVIEW_DIFF_BYTES);
    if(scope!="git")return turns_diff(root,{scope},REVIEW_DIFF_BYTES);
    DiffText out{REVIEW_DIFF_BYTES,{},{},0};
    JsonPtr listed(git_state(root,""));
    J *files=get(listed.get(),"files");
    for(size_t i=0;i<alen(files);i++){
        const std::string path=sget(at(files,i),"path");
        // An untracked directory is listed as "name/".
        if(path.empty()||path.back()=='/')continue;
        JsonPtr entry(git_state(root,path));
        out.add(path,std::string(sget(entry.get(),"staged_diff"))+sget(entry.get(),"diff"));
    }
    return out.finish();
}

void handle_serve_client(ServeState &st,SockFd cfd){
    HttpReq req;
    if(!read_http_request(cfd,req)){close_socket(cfd);return;}
    if(st.token.empty()&&!loopback_host(req,st.bound_port)){
        reply_error(cfd,403,"Forbidden host");
        return;
    }
    if(req.method=="GET"&&(req.path=="/"||req.path=="/index.html")){
        std::string_view html(WEB_CONSOLE_HTML);
        char hdr[256];
        snprintf(hdr,sizeof hdr,"HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n",html.size());
        send_all(cfd,hdr);send_all(cfd,html);close_socket(cfd);return;
    }
    if(!check_auth_and_origin(st,req)){
        reply_error(cfd,401,"Unauthorized");
        return;
    }
    if(req.method=="GET"&&req.path=="/api/health"){
        JsonPtr r(obj());
        put(r.get(),"ok",json_object_new_boolean(1));
        put(r.get(),"version",str(VERSION));
        put(r.get(),"protocol",json_object_new_int(2));
        J *capabilities=arr();
        for(const char *name:{"history","events.update","events.replay","session_meta","approval.options","approval.feedback",
                              "attachments","rewind","compact","model","files","changes","git","providers","mcp","commands","subagents","thoughts","members","review","discussion","search"})
            add(capabilities,str(name));
        put(r.get(),"capabilities",capabilities);
        put(r.get(),"workspace",str(st.base.root));
        put(r.get(),"sandbox_backend",str(sandbox_backend()));
        put(r.get(),"sandbox_net_support",json_object_new_boolean(sandbox_net_supported()));
        put(r.get(),"pid",json_object_new_int64(current_process_id()));
        reply(cfd,200,r.get());
        return;
    }
    if(req.method=="GET"&&req.path=="/api/workspaces"){
        JsonPtr list(history_workspaces(st.base));
        std::set<std::string> known;
        for(size_t i=0;i<alen(list.get());i++)known.insert(sget(at(list.get(),i),"workspace"));
        std::vector<std::string> active;
        {
            std::lock_guard glock(st.mutex);
            for(auto &[id,s]:st.sessions){std::lock_guard slock(s->mutex);active.push_back(s->workspace);}
        }
        active.emplace_back(st.base.root);
        for(const auto &workspace:active){
            if(!known.insert(workspace).second)continue;
            J *entry=obj();
            put(entry,"workspace",str(workspace.c_str()));
            put(entry,"conversations",json_object_new_int(0));
            put(entry,"updated",json_object_new_double(0));
            put(entry,"exists",json_object_new_boolean(1));
            add(list.get(),entry);
        }
        for(size_t i=0;i<alen(list.get());i++){
            J *entry=at(list.get(),i);
            put(entry,"default",json_object_new_boolean(!strcmp(sget(entry,"workspace"),st.base.root)));
        }
        JsonPtr r(obj());
        put(r.get(),"workspaces",list.release());
        reply(cfd,200,r.get());
        return;
    }
    if(req.method=="GET"&&req.path=="/api/history"){
        std::string workspace=query_text(req,"workspace");
        char canonical[PATH_MAX];
        if(workspace.empty())workspace=st.base.root;
        else if(canonical_directory(workspace.c_str(),canonical))workspace=canonical;
        JsonPtr list(history_list(st.base,workspace.c_str()));
        std::map<std::string,std::string> open;
        {
            std::lock_guard glock(st.mutex);
            for(auto &[id,s]:st.sessions){std::lock_guard slock(s->mutex);if(s->saved)open[s->conversation_id]=s->id;}
        }
        for(size_t i=0;i<alen(list.get());i++){
            J *entry=at(list.get(),i);
            json_object_object_del(entry,"deleted");
            if(auto found=open.find(sget(entry,"id"));found!=open.end())put(entry,"session_id",str(found->second.c_str()));
            else if(const std::string user=conversation_user(st.base,sget(entry,"id"));!user.empty())put(entry,"in_use",str(user.c_str()));
        }
        JsonPtr r(obj());
        put(r.get(),"workspace",str(workspace.c_str()));
        put(r.get(),"conversations",list.release());
        reply(cfd,200,r.get());
        return;
    }
    if(req.method=="GET"&&req.path=="/api/search"){
        const std::string query=query_text(req,"q");
        if(query.empty()||query.size()>400||!valid_utf8(query)){reply_error(cfd,400,tr("搜索内容须为 1 到 400 字节。"));return;}
        JsonPtr r(obj());
        put(r.get(),"results",history_search(st.base,query,30));
        reply(cfd,200,r.get());
        return;
    }
    if(req.method=="GET"&&req.path=="/api/config/providers"){
        JsonPtr store=st.store_now();
        const std::string active=sget(store.get(),"active_profile");
        J *list=arr();
        J *profiles=get(store.get(),"profiles");
        if(!json_object_is_type(profiles,json_type_object))profiles=nullptr;
        if(profiles){
            json_object_object_foreach(profiles,name,entry)add(list,provider_json(name,entry,active));
        }
        JsonPtr r(obj());
        put(r.get(),"active",str(active.c_str()));
        put(r.get(),"providers",list);
        reply(cfd,200,r.get());
        return;
    }
    // Model setup for clients without a terminal (DeskCode Desktop). Keys go
    // in, never out; they reach only the server they were saved for.
    if(req.method=="GET"&&req.path=="/api/config/presets"){
        J *list=arr();
        for(const auto &preset:provider_presets()){
            J *item=obj();
            put(item,"id",str(preset_id(preset)));
            put(item,"label",str(tr(preset.label)));
            put(item,"protocol",str(preset.protocol));
            put(item,"base_url",str(preset.base_url));
            put(item,"model",str(preset.model));
            put(item,"needs_key",json_object_new_boolean(!*preset.key));
            add(list,item);
        }
        JsonPtr r(obj());
        put(r.get(),"presets",list);
        reply(cfd,200,r.get());
        return;
    }
    if(req.method=="POST"&&req.path=="/api/config/models"){
        JsonPtr body=parse_body(req);
        if(!body){reply_error(cfd,400,tr("请求内容不是有效的 JSON。"));return;}
        ScratchApp scratch(st.base,"");
        if(store_load(&scratch.app)){reply_error(cfd,500,scratch.app.error);return;}
        const std::string protocol=sget(body.get(),"protocol");
        if(protocol!="openai"&&protocol!="anthropic"){reply_error(cfd,400,tr("接口类型应为 openai 或 anthropic。"));return;}
        JsonPtr probe(config_default("model-list"));
        put(probe.get(),"protocol",str(protocol.c_str()));
        put(probe.get(),"base_url",str(sget(body.get(),"base_url")));
        if(normalize_base_url(&scratch.app,probe.get())){reply_error(cfd,400,scratch.app.error);return;}
        std::string key=clean_secret_input(sget(body.get(),"api_key"));
        if(key.empty()){
            J *saved=get(get(scratch.app.store,"profiles"),sget(body.get(),"profile"));
            if(saved&&protocol==sget(saved,"protocol")&&same_endpoint(sget(saved,"base_url"),sget(probe.get(),"base_url")))key=sget(saved,"api_key");
            else for(const auto &preset:provider_presets())
                if(!strcmp(preset_id(preset),sget(body.get(),"preset"))&&*preset.key)key=preset.key;
        }
        put(probe.get(),"api_key",str(key.c_str()));
        put(probe.get(),"model",str("model-list"));
        scratch.app.error[0]=0;
        JsonPtr models(api_models(&scratch.app,probe.get()));
        if(!models){reply_error(cfd,502,*scratch.app.error?scratch.app.error:tr("服务商不支持模型列表；可手动填写模型名称。"));return;}
        JsonPtr r(obj());
        put(r.get(),"models",models.release());
        reply(cfd,200,r.get());
        return;
    }
    if(req.method=="POST"&&req.path=="/api/config/providers"){
        JsonPtr body=parse_body(req);
        if(!body){reply_error(cfd,400,tr("请求内容不是有效的 JSON。"));return;}
        ProfileEdit edit;
        edit.original=sget(body.get(),"original");
        edit.name=sget(body.get(),"profile");
        edit.preset=sget(body.get(),"preset");
        edit.protocol=sget(body.get(),"protocol");
        edit.base_url=sget(body.get(),"base_url");
        edit.model=sget(body.get(),"model");
        if(J *key=get(body.get(),"api_key");json_object_is_type(key,json_type_string)){edit.has_key=true;edit.api_key=json_object_get_string(key);}
        if(J *effort=get(body.get(),"reasoning_effort");json_object_is_type(effort,json_type_string)){edit.has_effort=true;edit.reasoning_effort=json_object_get_string(effort);}
        if(J *window=get(body.get(),"context_window");json_object_is_type(window,json_type_int))edit.context_window=json_object_get_int64(window);
        if(J *reported=get(body.get(),"reported_context_window");json_object_is_type(reported,json_type_int))edit.reported_context_window=json_object_get_int64(reported);
        edit.make_active=bget(body.get(),"make_active");
        ScratchApp scratch(st.base,"");
        int status=500;
        JsonPtr saved;
        {
            std::lock_guard clock(st.config_mutex);
            saved.reset(store_save_profile(&scratch.app,edit,status));
        }
        if(!saved){reply_error(cfd,status,scratch.app.error);return;}
        const std::string active=sget(scratch.app.store,"active_profile");
        JsonPtr r(obj());
        put(r.get(),"provider",provider_json(edit.name.c_str(),saved.get(),active));
        put(r.get(),"active",str(active.c_str()));
        reply(cfd,200,r.get());
        return;
    }
    if((req.method=="DELETE"&&req.path.starts_with("/api/config/providers/"))||(req.method=="POST"&&req.path=="/api/config/active")){
        ScratchApp scratch(st.base,"");
        int status=500,rc=-1;
        if(req.method=="DELETE"){
            const std::string name=url_decode(std::string_view(req.path).substr(strlen("/api/config/providers/")));
            std::lock_guard clock(st.config_mutex);
            rc=store_delete_profile(&scratch.app,name.c_str(),status);
        }else{
            JsonPtr body=parse_body(req);
            if(!body){reply_error(cfd,400,tr("请求内容不是有效的 JSON。"));return;}
            std::lock_guard clock(st.config_mutex);
            rc=store_set_active(&scratch.app,sget(body.get(),"profile"),status);
        }
        if(rc){reply_error(cfd,status,scratch.app.error);return;}
        JsonPtr r(obj());
        put(r.get(),"active",str(sget(scratch.app.store,"active_profile")));
        reply(cfd,200,r.get());
        return;
    }
    if(req.method=="GET"&&(req.path=="/api/mcp/status"||req.path=="/api/commands")){
        // Optional session: its workspace decides project plugins, skills and
        // commands; its published MCP counts fill in what is running.
        const std::string sid=query_text(req,"session");
        std::string workspace;
        JsonPtr running;
        if(!sid.empty()){
            std::shared_ptr<SharedSession> sess;
            {std::lock_guard glock(st.mutex);if(auto it=st.sessions.find(sid);it!=st.sessions.end())sess=it->second;}
            if(!sess){reply_error(cfd,404,tr("会话不存在或已关闭。"));return;}
            std::lock_guard slock(sess->mutex);
            workspace=sess->workspace;
            if(sess->mcp)running.reset(copy(sess->mcp.get()));
        }
        ScratchApp scratch(st.base,workspace);
        JsonPtr r(obj());
        if(req.path=="/api/mcp/status"){
            J *list=arr();
            auto describe=[&](J *servers,const char *source){
                if(!json_object_is_type(servers,json_type_object))return;
                json_object_object_foreach(servers,name,entry){
                    J *item=obj();
                    put(item,"name",str(name));
                    put(item,"source",str(source));
                    put(item,"transport",str(*sget(entry,"url")?"http":"stdio"));
                    if(*sget(entry,"url"))put(item,"host",str(safe_origin(sget(entry,"url")).c_str()));
                    put(item,"disabled",json_object_new_boolean(bget(entry,"disabled")));
                    put(item,"oauth",json_object_new_boolean(get(entry,"oauth")!=nullptr));
                    J *live=nullptr;
                    for(size_t i=0;i<alen(running.get());i++)if(!strcmp(sget(at(running.get(),i),"name"),name))live=at(running.get(),i);
                    put(item,"status",str(bget(entry,"disabled")?"disabled":live?"connected":running?"not_connected":"not_started"));
                    if(live){
                        for(const char *key:{"tools","resources","prompts"})put(item,key,copy(get(live,key)));
                    }
                    add(list,item);
                }
            };
            JsonPtr saved(mcp_load(scratch.app));
            if(saved)describe(saved.get(),"config");
            JsonPtr plugins(plugin_mcp_servers(scratch.app));
            if(plugins)describe(plugins.get(),"plugin");
            put(r.get(),"servers",list);
        }else{
            J *skills=arr(),*commands=arr(),*builtin=arr();
            for(const auto &skill:list_skills(scratch.app)){
                J *item=obj();
                put(item,"name",str(skill.name.c_str()));
                put(item,"description",str(skill.description.c_str()));
                put(item,"scope",str(skill.scope.c_str()));
                put(item,"shadowed",json_object_new_boolean(reserved_slash_command(skill.name)));
                add(skills,item);
            }
            for(const auto &command:list_custom_commands(scratch.app)){
                J *item=obj();
                put(item,"name",str(command.name.c_str()));
                put(item,"summary",str(command.summary.c_str()));
                put(item,"scope",str(command.scope.c_str()));
                add(commands,item);
            }
            for(const char *name:{"compact","rewind","model","plan","clear"})add(builtin,str(name));
            put(r.get(),"skills",skills);
            put(r.get(),"commands",commands);
            put(r.get(),"builtin",builtin);
        }
        reply(cfd,200,r.get());
        return;
    }
    if(req.path=="/api/sessions"){
        if(req.method=="GET"){
            JsonPtr r(obj());J *list=arr();
            {
                std::lock_guard glock(st.mutex);
                for(auto &[id,s]:st.sessions){
                    std::lock_guard slock(s->mutex);
                    add(list,session_summary_json(*s));
                }
            }
            put(r.get(),"sessions",list);
            reply(cfd,200,r.get());
            return;
        }
        if(req.method=="POST"){
            JsonPtr body=parse_body(req);
            if(!body){reply_error(cfd,400,tr("请求内容不是有效的 JSON。"));return;}
            std::shared_ptr<SharedSession> created;
            std::string error;
            int status=0;
            {
                std::lock_guard glock(st.mutex);
                if(st.sessions.size()>=SESSION_LIMIT){reply_error(cfd,429,tr("同时打开的会话太多了，请先关闭几个（对话仍保存在历史里）。"));return;}
                created=st.create_session(body.get(),error,status);
            }
            if(!created){
                JsonPtr e(err(status==409&&error.starts_with("sess-")?tr("这段对话已在另一个会话中打开。"):error.c_str()));
                if(error.starts_with("sess-"))put(e.get(),"session_id",str(error.c_str()));
                reply(cfd,status?status:400,e.get());
                return;
            }
            JsonPtr r(obj());
            {
                std::lock_guard slock(created->mutex);
                put(r.get(),"session",session_snapshot_json(*created));
            }
            reply(cfd,201,r.get());
            return;
        }
    }
    if(req.path.starts_with("/api/sessions/")){
        std::string rest=req.path.substr(strlen("/api/sessions/"));
        auto slash=rest.find('/');
        std::string sid=slash==std::string::npos?rest:rest.substr(0,slash);
        std::string action=slash==std::string::npos?"":rest.substr(slash+1);
        std::shared_ptr<SharedSession> sess;
        {
            std::lock_guard glock(st.mutex);
            auto it=st.sessions.find(sid);
            if(it!=st.sessions.end())sess=it->second;
        }
        if(!sess){reply_error(cfd,404,tr("会话不存在或已关闭。"));return;}

        if(action.empty()&&req.method=="GET"){
            JsonPtr snap;
            {std::lock_guard slock(sess->mutex);snap.reset(session_snapshot_json(*sess));}
            reply(cfd,200,snap.get());
            return;
        }
        if(action.empty()&&req.method=="PATCH"){
            JsonPtr body=parse_body(req);
            const std::string title=conversation_title(body?sget(body.get(),"title"):"",false);
            if(title.empty()){reply_error(cfd,400,tr("标题不能为空。"));return;}
            JsonPtr r;
            bool stored=true;
            {
                std::lock_guard slock(sess->mutex);
                sess->title=title;
                if(sess->saved)stored=save_meta(*sess);
                emit_meta(*sess);
                r.reset(session_summary_json(*sess));
            }
            if(!stored){reply_error(cfd,500,tr("无法保存对话记录，请检查本机配置目录。"));return;}
            reply(cfd,200,r.get());
            return;
        }
        if(action.empty()&&req.method=="DELETE"){
            const bool forget=query_value(req.query,"forget")=="1";
            bool removed=false;
            {
                // Only the request that takes the session out of the map
                // stops it, so two closes never clean it up twice.
                std::lock_guard glock(st.mutex);
                auto it=st.sessions.find(sid);
                if(it!=st.sessions.end()&&it->second==sess){st.sessions.erase(it);removed=true;}
            }
            if(!removed){reply_error(cfd,404,tr("会话不存在或已关闭。"));return;}
            st.stop_session(sess);
            bool forgotten=false;
            if(forget){
                std::lock_guard slock(sess->mutex);
                if(sess->saved){
                    JsonPtr config(obj());
                    forgotten=history_save(st.base,sess->conversation_id,sess->title,config.get(),true);
                }
            }
            JsonPtr r(obj());
            put(r.get(),"closed",json_object_new_boolean(1));
            put(r.get(),"forgotten",json_object_new_boolean(forgotten));
            reply(cfd,200,r.get());
            return;
        }
        if(action=="members"||action.starts_with("members/")){
            // POST members adds one; PATCH/DELETE members/<id> changes or
            // removes it; POST members/<id>/skip skips its turn this round.
            std::string mid=action=="members"?"":action.substr(strlen("members/"));
            bool skip=false;
            if(mid.ends_with("/skip")){mid.resize(mid.size()-5);skip=true;}
            JsonPtr body=req.method=="DELETE"?JsonPtr(obj()):parse_body(req);
            if(!body){reply_error(cfd,400,tr("请求内容不是有效的 JSON。"));return;}
            JsonPtr store=st.store_now();
            J *profiles=get(store.get(),"profiles");
            int status=200;
            std::string error;
            JsonPtr r(obj());
            {
                std::lock_guard slock(sess->mutex);
                auto found=std::find_if(sess->members.begin(),sess->members.end(),[&](const MemberDef &m){return !mid.empty()&&m.id==mid;});
                auto name_taken=[&](const std::string &name,const std::string &self){
                    return std::any_of(sess->members.begin(),sess->members.end(),[&](const MemberDef &m){
                        if(m.id==self||m.name.size()!=name.size())return false;
                        for(size_t i=0;i<name.size();i++)
                            if(std::tolower(static_cast<unsigned char>(m.name[i]))!=std::tolower(static_cast<unsigned char>(name[i])))return false;
                        return true;
                    });
                };
                // The fields given, checked against the rules every member follows.
                auto apply=[&](MemberDef &member)->bool{
                    if(J *v=get(body.get(),"name");v){member.name=json_object_get_string(v);}
                    if(J *v=get(body.get(),"persona");v){member.persona=json_object_get_string(v);}
                    if(J *v=get(body.get(),"profile");v){member.profile=json_object_get_string(v);}
                    if(J *v=get(body.get(),"permission");v){member.permission=json_object_get_string(v);}
                    if(J *v=get(body.get(),"join");v){member.join=json_object_get_boolean(v);}
                    if(J *v=get(body.get(),"review");v){member.review=json_object_get_boolean(v);}
                    if(J *v=get(body.get(),"autofix");v){member.autofix=json_object_get_boolean(v);}
                    if(!member_name_valid(member.name)){status=400;error=tr("成员名称最多 24 个字，只能用文字、数字、- 和 _，不能叫 DeskCode。");return false;}
                    if(name_taken(member.name,member.id)){status=409;error=tr("已经有同名的成员。");return false;}
                    if(!member_permission_valid(member.permission)){status=400;error=tr("成员权限只能是 chat、read 或 write。");return false;}
                    if(!get(profiles,member.profile.c_str())&&member.profile!=sess->profile){status=400;error=tr("没有这个模型配置。");return false;}
                    if(member.persona.size()>4000){status=400;error=tr("身份说明最多 4000 字节。");return false;}
                    return true;
                };
                if(skip&&req.method=="POST"){
                    const auto seat=sess->seat_cancel.find(mid);
                    if(seat!=sess->seat_cancel.end())seat->second->store(true,std::memory_order_relaxed);
                    else if(found==sess->members.end()){status=404;error=tr("没有这位成员。");}
                    else if(sess->speaker==mid)sess->member_cancel.store(true,std::memory_order_relaxed);
                    else{
                        auto queued=std::find(sess->round_queue.begin(),sess->round_queue.end(),mid);
                        if(queued==sess->round_queue.end()){status=409;error=tr("这位成员现在不在发言队列里。");}
                        else sess->round_queue.erase(queued);
                    }
                }else if(mid.empty()&&req.method=="POST"){
                    MemberDef member;
                    char id[33];
                    id_string(id);
                    member.id=std::string("m")+std::string(id).substr(0,11);
                    member.join=!get(body.get(),"join")||bget(body.get(),"join");
                    member.profile=sess->profile;
                    if(sess->members.size()>=MEMBER_LIMIT){status=409;error=tr("一段对话最多邀请 8 位成员。");}
                    else if(apply(member)){
                        sess->members.push_back(member);
                        put(r.get(),"member",member_json(member));
                        status=201;
                    }
                }else if(!mid.empty()&&req.method=="PATCH"){
                    if(found==sess->members.end()){status=404;error=tr("没有这位成员。");}
                    else{
                        MemberDef changed=*found;
                        if(apply(changed)){
                            *found=changed;
                            put(r.get(),"member",member_json(changed));
                        }
                    }
                }else if(!mid.empty()&&req.method=="DELETE"){
                    if(found==sess->members.end()){status=404;error=tr("没有这位成员。");}
                    else{
                        std::erase(sess->round_queue,mid);
                        if(sess->speaker==mid)sess->member_cancel.store(true,std::memory_order_relaxed);
                        if(const auto seat=sess->seat_cancel.find(mid);seat!=sess->seat_cancel.end())seat->second->store(true,std::memory_order_relaxed);
                        sess->members.erase(found);
                        sess->member_usage.erase(mid);
                        sess->member_cost.erase(mid);
                        put(r.get(),"removed",json_object_new_boolean(1));
                    }
                }else{
                    status=405;
                    error="Method not allowed";
                }
                if(status<300&&!skip&&!save_members(*sess)){status=500;error=tr("无法保存对话记录，请检查本机配置目录。");}
                if(status<300)emit_meta(*sess);
            }
            if(status>=300){reply_error(cfd,status,error.c_str());return;}
            reply(cfd,status,r.get());
            return;
        }
        if(action=="mode"&&req.method=="POST"){
            JsonPtr body=parse_body(req);
            const std::string m=sget(body.get(),"mode");
            JsonPtr r;
            {
                std::lock_guard slock(sess->mutex);
                const std::string before=sess->mode;
                if(valid_mode_str(m))sess->mode=m;
                if(json_object_object_get_ex(body.get(),"no_net",nullptr))sess->no_net=bget(body.get(),"no_net");
                // An idle session has no worker turn to pick the change up from.
                if(!sess->running)apply_requested_settings(*sess);
                if(sess->mode!=before)broadcast_update(*sess,session_events::mode_update(sess->mode.c_str()));
                if(sess->saved&&sess->mode!=before)save_meta(*sess);
                emit_meta(*sess);
                r.reset(session_summary_json(*sess));
            }
            reply(cfd,200,r.get());
            return;
        }
        if(action=="prompt"&&req.method=="POST"){
            JsonPtr body=parse_body(req);
            const std::string prompt=sget(body.get(),"prompt");
            J *attachments=get(body.get(),"attachments");
            if((prompt.empty()&&!alen(attachments))||prompt.size()>262144||!valid_utf8(prompt)){reply_error(cfd,400,tr("需求太长了：最多 256 KB。长日志可以存成文件，再用 @ 引用。"));return;}
            if(alen(attachments)>8){reply_error(cfd,400,tr("附件最多 8 个。"));return;}
            std::string workspace;
            {std::lock_guard slock(sess->mutex);workspace=sess->workspace;}
            // Images go to the workspace image cache and files become
            // @mentions, the same forms the terminal composer produces.
            std::string task=prompt;
            JsonPtr shown(arr());
            ScratchApp scratch(st.base,workspace);
            for(size_t i=0;i<alen(attachments);i++){
                J *item=at(attachments,i);
                const std::string_view type=sget(item,"type");
                std::string token;
                J *record=obj();
                put(record,"type",str(std::string(type).c_str()));
                if(type=="image"){
                    token=stage_image(scratch.app,base64_decode(sget(item,"data")));
                    if(token.empty()){json_object_put(record);reply_error(cfd,400,scratch.app.error);return;}
                    if(*sget(item,"name"))put(record,"name",str(sget(item,"name")));
                }else if(type=="file"){
                    const std::string path=sget(item,"path");
                    if(path.empty()||path.find_first_of("\"\r\n")!=std::string::npos){json_object_put(record);reply_error(cfd,400,tr("附件路径无效。"));return;}
                    token=path.find(' ')!=std::string::npos?"@\""+path+"\"":"@"+path;
                    put(record,"path",str(path.c_str()));
                }else{json_object_put(record);reply_error(cfd,400,tr("附件类型只能是 image 或 file。"));return;}
                add(shown.get(),record);
                if(!task.empty()&&task.back()!=' '&&task.back()!='\n')task+=' ';
                task+=token;
            }
            char turn[33];
            id_string(turn);
            const std::string m=sget(body.get(),"mode");
            const std::string review=sget(body.get(),"review");
            J *discuss=get(body.get(),"discuss");
            std::vector<std::string> seats;
            bool closed=false,reviewer=true,scope=true,table=true;
            {
                std::lock_guard slock(sess->mutex);
                closed=sess->stop_worker;
                if(discuss){
                    J *listed=get(discuss,"members");
                    for(size_t i=0;i<alen(listed);i++){
                        const char *text=json_object_get_string(at(listed,i));
                        const std::string id=text?text:"";
                        const bool known=id==MAIN_SEAT||std::any_of(sess->members.begin(),sess->members.end(),[&](const MemberDef &m){return m.id==id;});
                        if(!known||std::find(seats.begin(),seats.end(),id)!=seats.end()){table=false;break;}
                        seats.push_back(id);
                    }
                    table=table&&seats.size()>=2&&seats.size()<=MEMBER_LIMIT;
                }
                if(!review.empty()){
                    reviewer=!parse_mentions(prompt,sess->members).members.empty();
                    scope=review=="git"||review=="session"||std::find(sess->turn_ids.begin(),sess->turn_ids.end(),review)!=sess->turn_ids.end();
                }
            }
            if(closed){reply_error(cfd,409,tr("会话已关闭。"));return;}
            if(!reviewer){reply_error(cfd,400,tr("请先用 @名称 指定由谁审核。"));return;}
            if(!scope){reply_error(cfd,404,tr("没有这一轮对话。"));return;}
            if(!table){reply_error(cfd,400,tr("讨论的参与者无效：至少要有两位，最多 8 位。"));return;}
            {
                std::lock_guard slock(sess->mutex);
                if(valid_mode_str(m))sess->mode=m;
                WorkerCommand command;
                command.text=task;
                command.display=prompt;
                command.turn_id=turn;
                command.review=review;
                if(discuss){
                    command.discuss=std::clamp(json_object_get_int(get(discuss,"rounds")),1,DISCUSSION_ROUNDS);
                    command.seats=std::move(seats);
                }
                enqueue_prompt(*sess,std::move(command),shown.get(),false);
            }
            JsonPtr r(obj());
            put(r.get(),"accepted",json_object_new_boolean(1));
            put(r.get(),"session_id",str(sess->id.c_str()));
            put(r.get(),"turn_id",str(turn));
            reply(cfd,202,r.get());
            return;
        }
        if(action=="approve"&&req.method=="POST"){
            JsonPtr body=parse_body(req);
            const std::string option=sget(body.get(),"option");
            if(!option.empty()&&option!="allow"&&option!="allow_always"&&option!="reject"){reply_error(cfd,400,tr("option 只能是 allow、allow_always 或 reject。"));return;}
            const bool allow=option.empty()?bget(body.get(),"allow"):option!="reject";
            std::string feedback=sget(body.get(),"feedback");
            if(feedback.size()>4096||!valid_utf8(feedback)){reply_error(cfd,400,tr("拒绝理由须为 4096 字节以内的文本。"));return;}
            const std::string req_id=sget(body.get(),"request_id");
            bool matched=false;
            {
                std::lock_guard slock(sess->mutex);
                if(sess->pending_flag&&(req_id.empty()||req_id==sess->pending_req_id)){
                    sess->pending_decision=allow?1:0;
                    sess->pending_option=option.empty()?(allow?"allow":"reject"):option;
                    sess->pending_feedback=allow?std::string():feedback;
                    sess->cv.notify_all();
                    matched=true;
                }
            }
            JsonPtr r(obj());
            put(r.get(),"resolved",json_object_new_boolean(matched));
            send_json(cfd,matched?200:409,matched?"OK":"Conflict",r.get());
            close_socket(cfd);
            return;
        }
        if(action=="cancel"&&req.method=="POST"){
            JsonPtr body=parse_body(req);
            sess->turn_cancelled.store(true,std::memory_order_relaxed);
            sess->member_cancel.store(true,std::memory_order_relaxed);
            size_t dropped=0;
            {
                std::lock_guard slock(sess->mutex);
                for(auto &seat:sess->seat_cancel)seat.second->store(true,std::memory_order_relaxed);
                if(sess->pending_flag){sess->pending_decision=0;sess->cv.notify_all();}
                if(bget(body.get(),"clear_queue")){
                    // Queued requests the user takes back; commands waiting
                    // for an answer are left alone.
                    std::erase_if(sess->queue,[&](const WorkerCommand &command){
                        if(command.kind!=WorkerCommand::Prompt)return false;
                        for(auto &entry:sess->transcript)
                            if(!strcmp(sget(entry.get(),"turn_id"),command.turn_id.c_str()))put(entry.get(),"status",str("cancelled"));
                        dropped++;
                        return true;
                    });
                    if(dropped){
                        JsonPtr ev(obj());
                        put(ev.get(),"session_id",str(sess->id.c_str()));
                        put(ev.get(),"dropped",json_object_new_int64(static_cast<int64_t>(dropped)));
                        broadcast_sse(*sess,"queue_cleared",ev.get());
                        emit_meta(*sess);
                    }
                }
            }
            JsonPtr r(obj());
            put(r.get(),"cancelled",json_object_new_boolean(1));
            put(r.get(),"dropped",json_object_new_int64(static_cast<int64_t>(dropped)));
            reply(cfd,200,r.get());
            return;
        }
        if(action=="rewind"&&req.method=="POST"){
            JsonPtr body=parse_body(req);
            WorkerCommand command;
            command.kind=WorkerCommand::Rewind;
            command.turn_id=sget(body.get(),"turn_id");
            command.files=!json_object_object_get_ex(body.get(),"files",nullptr)||bget(body.get(),"files");
            if(!history_valid_id(command.turn_id)){reply_error(cfd,400,tr("turn_id 无效。"));return;}
            run_on_worker(cfd,*sess,std::move(command),60);
            return;
        }
        if(action=="compact"&&req.method=="POST"){
            WorkerCommand command;
            command.kind=WorkerCommand::Compact;
            run_on_worker(cfd,*sess,std::move(command),600);
            return;
        }
        if(action=="model"&&req.method=="POST"){
            JsonPtr body=parse_body(req);
            WorkerCommand command;
            command.kind=WorkerCommand::Model;
            command.text=sget(body.get(),"profile");
            if(command.text.empty()){reply_error(cfd,400,tr("请指定模型配置名称（profile）。"));return;}
            run_on_worker(cfd,*sess,std::move(command),30);
            return;
        }
        if(action=="files"&&req.method=="GET"){
            std::string workspace;
            {std::lock_guard slock(sess->mutex);workspace=sess->workspace;}
            ScratchApp scratch(st.base,workspace);
            const std::string q=query_text(req,"q");
            int limit=atoi(query_value(req.query,"limit").c_str());
            if(limit<=0||limit>100)limit=20;
            J *files=arr();
            for(const auto &file:workspace_complete_files(scratch.app,q,static_cast<size_t>(limit)))add(files,str(file.c_str()));
            JsonPtr r(obj());
            put(r.get(),"files",files);
            reply(cfd,200,r.get());
            return;
        }
        if(action=="changes"&&req.method=="GET"){
            std::string workspace;
            std::vector<std::string> turns;
            {std::lock_guard slock(sess->mutex);workspace=sess->workspace;turns=sess->turn_ids;}
            const std::string path=query_text(req,"path");
            JsonPtr r(obj());
            J *files=arr();
            for(const auto &change:session_changes(workspace,turns)){
                if(!path.empty()&&change.path!=path)continue;
                add(files,change_json(workspace,change,!path.empty()));
            }
            if(!path.empty()&&!alen(files)){json_object_put(files);reply_error(cfd,404,tr("本会话没有改动这个文件。"));return;}
            put(r.get(),"files",files);
            reply(cfd,200,r.get());
            return;
        }
        if(action=="git"&&req.method=="GET"){
            std::string workspace;
            {std::lock_guard slock(sess->mutex);workspace=sess->workspace;}
            JsonPtr r(git_state(workspace,query_text(req,"path")));
            reply(cfd,200,r.get());
            return;
        }
        if(action=="events"&&req.method=="GET"){
            const char *sse_hdr="HTTP/1.1 200 OK\r\nContent-Type: text/event-stream; charset=utf-8\r\nCache-Control: no-cache\r\nConnection: keep-alive\r\n\r\n";
            if(!send_all(cfd,sse_hdr)){close_socket(cfd);return;}
            auto sub=std::make_shared<SseSubscriber>();
            std::string initial;
            bool closed=false;
            {
                std::string last;
                if(auto it=req.headers.find("last-event-id");it!=req.headers.end())last=it->second;
                else last=query_value(req.query,"last_event_id");
                char *end=nullptr;
                const unsigned long long resume=last.empty()?0:strtoull(last.c_str(),&end,10);
                const bool numeric=!last.empty()&&end&&!*end;
                std::lock_guard slock(sess->mutex);
                closed=sess->stop_worker;
                // Replay what a reconnecting client missed when the log still
                // has it; otherwise start from a full snapshot.
                const bool replay=numeric&&resume<=sess->event_seq&&
                    (resume==sess->event_seq||(!sess->event_log.empty()&&sess->event_log.front().first<=resume+1));
                if(replay){
                    for(const auto &[id,frame]:sess->event_log)if(id>resume)initial+=frame;
                }else{
                    JsonPtr snap(session_snapshot_json(*sess));
                    put(snap.get(),"session_id",str(sess->id.c_str()));
                    initial="id: "+std::to_string(sess->event_seq)+"\nevent: snapshot\ndata: "+json_str(snap.get())+"\n\n";
                }
                if(closed){
                    JsonPtr ev(obj());
                    put(ev.get(),"session_id",str(sess->id.c_str()));
                    initial+="event: session_closed\ndata: "+json_str(ev.get())+"\n\n";
                }else sess->subscribers.push_back(sub);
            }
            if(closed){send_all(cfd,initial);close_socket(cfd);return;}
            if(!initial.empty()&&!send_all(cfd,initial)){
                std::lock_guard slock(sub->mutex);sub->closed=true;
                close_socket(cfd);return;
            }
            for(;;){
                std::string frame;
                {
                    std::unique_lock slock(sub->mutex);
                    sub->cv.wait_for(slock,std::chrono::seconds(15),[&]{return sub->closed||!sub->events.empty()||interrupted!=0;});
                    if(!sub->events.empty()){
                        frame=std::move(sub->events.front());
                        sub->events.pop_front();
                        sub->bytes-=std::min(sub->bytes,frame.size());
                    }else if(sub->closed||interrupted!=0)break;
                    else frame=": ping\n\n";
                }
                if(!send_all(cfd,frame))break;
            }
            {std::lock_guard slock(sub->mutex);sub->closed=true;}
            close_socket(cfd);
            return;
        }
    }
    reply_error(cfd,404,"Not found");
}
} // namespace

int serve_main(App &app,int argc,char **argv,int first){
    std::string host="127.0.0.1";
    int port=7890;
    std::string token=env_value("DESK_SERVE_TOKEN")?env_value("DESK_SERVE_TOKEN"):"";
    // A token handed over in the environment (the desktop client does this)
    // stays out of the log; one from --token or made up here is shown.
    bool show_token=token.empty();
    std::string port_file;
    // Clients that create their own sessions (the desktop app) skip the
    // session opened in the starting directory.
    bool initial_session=true;
    for(int i=first;i<argc;i++){
        if(!strcmp(argv[i],"--host")&&i+1<argc)host=argv[++i];
        else if(!strcmp(argv[i],"--port")&&i+1<argc)port=atoi(argv[++i]);
        else if(!strcmp(argv[i],"--token")&&i+1<argc){token=argv[++i];show_token=true;}
        else if(!strcmp(argv[i],"--port-file")&&i+1<argc)port_file=argv[++i];
        else if(!strcmp(argv[i],"--no-net"))app.sandbox_no_net=true;
        else if(!strcmp(argv[i],"--notify"))app.notify=true;
        else if(!strcmp(argv[i],"--no-session"))initial_session=false;
        else{fprintf(stderr,"%s\n",tr("用法：desk serve [--host 127.0.0.1] [--port 7890] [--port-file 文件] [--token 密钥] [--no-net] [--notify] [--no-session]"));return 2;}
    }
    if(port<0||port>65535){fprintf(stderr,"%s\n",tr("端口号无效（0..65535）。"));return 2;}
    const bool is_loopback=(host=="127.0.0.1"||host=="localhost");
    if(!is_loopback&&token.empty()){
        char rnd[33]{};id_string(rnd);
        token=rnd;
    }

    SockFd lfd=socket(AF_INET,SOCK_STREAM,0);
    if(lfd==BAD_SOCK){fprintf(stderr,"%s\n",tr("无法创建监听套接字。"));return 1;}
    int reuse=1;
#ifdef _WIN32
    SetHandleInformation(reinterpret_cast<HANDLE>(lfd),HANDLE_FLAG_INHERIT,0);
    setsockopt(lfd,SOL_SOCKET,SO_REUSEADDR,reinterpret_cast<const char *>(&reuse),sizeof reuse);
#else
    fcntl(lfd,F_SETFD,FD_CLOEXEC);
    setsockopt(lfd,SOL_SOCKET,SO_REUSEADDR,&reuse,sizeof reuse);
#endif
    sockaddr_in addr{};
    addr.sin_family=AF_INET;
    if(host=="localhost"||host=="127.0.0.1")addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    else if(host=="0.0.0.0")addr.sin_addr.s_addr=htonl(INADDR_ANY);
    else if(inet_pton(AF_INET,host.c_str(),&addr.sin_addr)!=1){
        close_socket(lfd);
        fprintf(stderr,"%s\n",tr("监听地址无效，请使用 127.0.0.1 或有效的 IPv4 地址。"));
        return 2;
    }
    addr.sin_port=htons(static_cast<uint16_t>(port));
#ifdef _WIN32
    int alen_sz=sizeof addr;
    if(bind(lfd,reinterpret_cast<sockaddr *>(&addr),sizeof addr)==SOCKET_ERROR||getsockname(lfd,reinterpret_cast<sockaddr *>(&addr),&alen_sz)==SOCKET_ERROR||listen(lfd,32)==SOCKET_ERROR){
        close_socket(lfd);fprintf(stderr,"%s\n",tr("无法绑定 desk serve 监听端口。"));return 1;
    }
#else
    socklen_t alen_sz=sizeof addr;
    if(bind(lfd,reinterpret_cast<sockaddr *>(&addr),sizeof addr)!=0||getsockname(lfd,reinterpret_cast<sockaddr *>(&addr),&alen_sz)!=0||listen(lfd,32)!=0){
        close_socket(lfd);fprintf(stderr,"%s\n",tr("无法绑定 desk serve 监听端口。"));return 1;
    }
#endif
    const int actual_port=ntohs(addr.sin_port);
    // The desktop app starts serve with DESK_SERVE_WATCH_PARENT=1 (its process
    // id on Windows): if the app dies without stopping it, serve exits too
    // instead of keeping its conversations locked.
    std::atomic<bool> watch_stop{false};
    std::thread parent_watch;
#ifdef _WIN32
    if(const char *watch=env_value("DESK_SERVE_WATCH_PARENT");watch&&*watch){
        const DWORD pid=strtoul(watch,nullptr,10);
        if(HANDLE parent=pid>1?OpenProcess(SYNCHRONIZE,FALSE,pid):nullptr)
            parent_watch=std::thread([parent,&watch_stop]{
                while(!watch_stop.load(std::memory_order_relaxed)&&!interrupted.load(std::memory_order_relaxed))
                    if(WaitForSingleObject(parent,300)==WAIT_OBJECT_0){interrupted=1;break;}
                CloseHandle(parent);
            });
    }
#else
    if(const char *watch=env_value("DESK_SERVE_WATCH_PARENT");watch&&!strcmp(watch,"1")){
        const pid_t parent=getppid();
        parent_watch=std::thread([parent,&watch_stop]{
            while(!watch_stop.load(std::memory_order_relaxed)&&!interrupted.load(std::memory_order_relaxed)){
                if(getppid()!=parent){interrupted=1;break;}
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
            }
        });
    }
#endif
    struct WatchJoin {
        std::atomic<bool> &stop;
        std::thread &thread;
        ~WatchJoin(){stop=true;if(thread.joinable())thread.join();}
    } watch_join{watch_stop,parent_watch};
    ServeState state{app,token,actual_port,{},0,0,{},{}};
    if(initial_session){
        std::lock_guard glock(state.mutex);
        JsonPtr first(obj());
        std::string error;
        int status=0;
        state.create_session(first.get(),error,status);
    }
    if(!port_file.empty()){
        std::string ptxt=std::to_string(actual_port)+"\n";
        atomic_file(port_file.c_str(),ptxt.data(),ptxt.size(),0600);
    }
    const std::string display_host=(host=="0.0.0.0")?"127.0.0.1":host;
    fprintf(stderr,"DeskCode Serve %s listening on http://%s:%d%s\n",VERSION,display_host.c_str(),actual_port,
            token.empty()?"":show_token?("?token="+token).c_str():" (token from DESK_SERVE_TOKEN)");
    fflush(stderr);

    constexpr size_t MAX_SERVE_CLIENTS=64;
    std::mutex client_mutex;
    std::condition_variable client_cv;
    size_t active_clients=0;
    while(!interrupted){
#ifdef _WIN32
        fd_set rfds;FD_ZERO(&rfds);FD_SET(lfd,&rfds);
        timeval tv{0,150000};
        if(select(0,&rfds,nullptr,nullptr,&tv)<=0)continue;
        SockFd cfd=accept(lfd,nullptr,nullptr);
        if(cfd==BAD_SOCK)continue;
        SetHandleInformation(reinterpret_cast<HANDLE>(cfd),HANDLE_FLAG_INHERIT,0);
        DWORD snd_tmo=15000;
        setsockopt(cfd,SOL_SOCKET,SO_SNDTIMEO,reinterpret_cast<const char *>(&snd_tmo),sizeof snd_tmo);
#else
        pollfd pfd{lfd,POLLIN,0};
        if(poll(&pfd,1,150)<=0)continue;
        SockFd cfd=accept(lfd,nullptr,nullptr);
        if(cfd<0){if(errno==EINTR)continue;break;}
        fcntl(cfd,F_SETFD,FD_CLOEXEC);
        timeval snd_tmo{15,0};
        setsockopt(cfd,SOL_SOCKET,SO_SNDTIMEO,&snd_tmo,sizeof snd_tmo);
#endif
        {
            std::lock_guard lock(client_mutex);
            if(active_clients>=MAX_SERVE_CLIENTS){close_socket(cfd);continue;}
            ++active_clients;
        }
        std::thread([&state,&client_mutex,&client_cv,&active_clients,cfd]{
            struct ClientSlotGuard {
                std::mutex &m;
                std::condition_variable &cv;
                size_t &cnt;
                ~ClientSlotGuard(){
                    std::lock_guard lock(m);
                    --cnt;
                    cv.notify_all();
                }
            } slot{client_mutex,client_cv,active_clients};
            handle_serve_client(state,cfd);
        }).detach();
    }
    close_socket(lfd);
    state.shutdown_all();
    {
        std::unique_lock lock(client_mutex);
        client_cv.wait_for(lock,std::chrono::seconds(5),[&]{return active_clients==0;});
    }
    return 0;
}

namespace {
std::string attach_http(const char *method,const std::string &url,const std::string &token,const std::string &body,long &status_out){
    status_out=0;
    CurlHandle h(curl_easy_init());
    if(!h)return {};
    std::string resp;
    HttpHeaders hdrs;
    hdrs.append("Content-Type: application/json");
    if(!token.empty())hdrs.append("Authorization: Bearer "+token);
    auto writer=+[](char *ptr,size_t sz,size_t cnt,void *ud)->size_t{
        auto *out=static_cast<std::string *>(ud);
        if(sz&&cnt>SIZE_MAX/sz)return 0;
        size_t n=sz*cnt;
        if(n>4194304-out->size())return 0;
        try{out->append(ptr,n);}catch(...){return 0;}
        return n;
    };
    CurlRequest req(h.get());
    curl_easy_setopt(h.get(),CURLOPT_URL,url.c_str());
    curl_easy_setopt(h.get(),CURLOPT_HTTPHEADER,hdrs.get());
    curl_easy_setopt(h.get(),CURLOPT_CONNECTTIMEOUT_MS,5000L);
    curl_easy_setopt(h.get(),CURLOPT_TIMEOUT_MS,15000L);
    curl_easy_setopt(h.get(),CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(h.get(),CURLOPT_WRITEFUNCTION,writer);
    curl_easy_setopt(h.get(),CURLOPT_WRITEDATA,&resp);
    if(!strcmp(method,"POST")){
        curl_easy_setopt(h.get(),CURLOPT_POST,1L);
        curl_easy_setopt(h.get(),CURLOPT_POSTFIELDS,body.c_str());
        curl_easy_setopt(h.get(),CURLOPT_POSTFIELDSIZE,static_cast<long>(body.size()));
    }
    if(curl_easy_perform(h.get())!=CURLE_OK)return {};
    curl_easy_getinfo(h.get(),CURLINFO_RESPONSE_CODE,&status_out);
    return resp;
}
} // namespace

int attach_main(App &,int argc,char **argv,int first){
    std::string base_url="http://127.0.0.1:7890";
    std::string session_id,prompt,approve_decision;
    std::string token=env_value("DESK_SERVE_TOKEN")?env_value("DESK_SERVE_TOKEN"):"";
    bool json_out=false;
    for(int i=first;i<argc;i++){
        const char *a=argv[i];
        if(!strcmp(a,"--session")&&i+1<argc)session_id=argv[++i];
        else if((!strcmp(a,"-p")||!strcmp(a,"--print"))&&i+1<argc)prompt=argv[++i];
        else if(!strcmp(a,"--token")&&i+1<argc)token=argv[++i];
        else if(!strcmp(a,"--approve")&&i+1<argc)approve_decision=argv[++i];
        else if(!strcmp(a,"--json"))json_out=true;
        else if(a[0]!='-'&&!strncmp(a,"http",4))base_url=a;
        else{fprintf(stderr,"%s\n",tr("用法：desk attach [http://127.0.0.1:7890] [--session ID] [-p 需求] [--approve allow|deny] [--token 密钥]"));return 2;}
    }
    while(!base_url.empty()&&base_url.back()=='/')base_url.pop_back();

    long status=0;
    if(session_id.empty()){
        std::string sraw=attach_http("GET",base_url+"/api/sessions",token,{},status);
        if(status<200||status>=300){fprintf(stderr,"%s\n",tr("无法连接 desk serve 守护服务。"));return 1;}
        JsonPtr sdoc(json_tokener_parse(sraw.c_str()));
        J *slist=get(sdoc.get(),"sessions");
        if(alen(slist)>0)session_id=sget(at(slist,alen(slist)-1),"id");
        else{
            std::string craw=attach_http("POST",base_url+"/api/sessions",token,"{}",status);
            JsonPtr cdoc(json_tokener_parse(craw.c_str()));
            session_id=sget(get(cdoc.get(),"session"),"id");
        }
    }
    if(session_id.empty()){fprintf(stderr,"%s\n",tr("无法获取共享会话 ID。"));return 1;}

    if(!approve_decision.empty()){
        const bool allow=(approve_decision=="allow"||approve_decision=="yes"||approve_decision=="1");
        JsonPtr body(obj());put(body.get(),"allow",json_object_new_boolean(allow));
        std::string r=attach_http("POST",base_url+"/api/sessions/"+session_id+"/approve",token,json_str(body.get()),status);
        if(json_out||(status!=409&&(status<200||status>=300)))puts(r.c_str());
        else puts(status==409?tr("当前没有待批准的操作。"):allow?tr("已批准。"):tr("已拒绝。"));
        return (status>=200&&status<300)?0:1;
    }

    if(prompt.empty()){
        std::string snap=attach_http("GET",base_url+"/api/sessions/"+session_id,token,{},status);
        if(status<200||status>=300){fprintf(stderr,"%s\n",tr("无法读取共享会话状态。"));return 1;}
        puts(snap.c_str());
        return 0;
    }

    // Open SSE stream BEFORE posting prompt so zero chunks are missed!
    struct StreamCtx {
        std::string buffer,event_name,data_lines,reply,final_status;
        int64_t tokens=0;
        std::atomic<bool> done{false};
        bool printed_chunks=false,json_mode=false;
    } ctx{};
    ctx.json_mode=json_out;

    CurlHandle sse(curl_easy_init());
    if(!sse)return 1;
    HttpHeaders hdrs;
    hdrs.append("Accept: text/event-stream");
    if(!token.empty())hdrs.append("Authorization: Bearer "+token);
    std::string events_url=base_url+"/api/sessions/"+session_id+"/events";
    std::atomic<bool> sse_connected{false};

    auto sse_writer=+[](char *ptr,size_t sz,size_t cnt,void *ud)->size_t{
        auto *c=static_cast<StreamCtx *>(ud);
        try{
            if(sz&&cnt>SIZE_MAX/sz)return 0;
            size_t n=sz*cnt;
            if(n>RESPONSE_LIMIT-c->buffer.size())return 0;
            c->buffer.append(ptr,n);
            std::string_view rem(c->buffer);
            for(;;){
                auto nl=rem.find('\n');
                if(nl==std::string_view::npos)break;
                std::string_view line=rem.substr(0,nl);
                rem.remove_prefix(nl+1);
                if(!line.empty()&&line.back()=='\r')line.remove_suffix(1);
                if(line.empty()){
                    if(!c->event_name.empty()&&!c->data_lines.empty()){
                        JsonPtr payload(json_tokener_parse(c->data_lines.c_str()));
                        if(c->event_name=="chunk"){
                            const char *t=sget(payload.get(),"text");
                            c->reply+=t;
                            c->printed_chunks=true;
                            if(!c->json_mode){fputs(t,stdout);fflush(stdout);}
                        }else if(c->event_name=="assistant_text"){
                            const char *t=sget(payload.get(),"text");
                            if(!bget(payload.get(),"streamed")){
                                c->reply+=t;
                                if(!c->json_mode){fputs(t,stdout);fputc('\n',stdout);fflush(stdout);}
                            }else if(!c->json_mode){
                                fputc('\n',stdout);fflush(stdout);
                            }
                        }else if(c->event_name=="turn_done"){
                            c->final_status=sget(payload.get(),"status");
                            c->tokens=json_object_get_int64(get(payload.get(),"tokens"));
                            c->done.store(true,std::memory_order_relaxed);
                            c->event_name.clear();c->data_lines.clear();
                            return 0; // End SSE transfer cleanly once turn completes.
                        }
                    }
                    c->event_name.clear();
                    c->data_lines.clear();
                }else if(line.starts_with("event:")){
                    std::string_view ev=line.substr(6);
                    while(!ev.empty()&&ev.front()==' ')ev.remove_prefix(1);
                    c->event_name.assign(ev);
                }else if(line.starts_with("data:")){
                    std::string_view d=line.substr(5);
                    if(!d.empty()&&d.front()==' ')d.remove_prefix(1);
                    if(!c->data_lines.empty())c->data_lines+='\n';
                    c->data_lines.append(d);
                }
            }
            const size_t consumed=c->buffer.size()-rem.size();
            if(consumed)c->buffer.erase(0,consumed);
            return n;
        }catch(...){return 0;}
    };
    auto sse_hdr_cb=+[](char *ptr,size_t sz,size_t cnt,void *ud)->size_t{
        if(sz&&cnt>SIZE_MAX/sz)return 0;
        size_t n=sz*cnt;
        std::string_view sv(ptr,n);
        if(sv.find("200")!=std::string_view::npos)static_cast<std::atomic<bool> *>(ud)->store(true,std::memory_order_relaxed);
        return n;
    };
    auto sse_prog=+[](void *ud,curl_off_t,curl_off_t,curl_off_t,curl_off_t)->int{
        auto *c=static_cast<StreamCtx *>(ud);
        return (interrupted||c->done.load(std::memory_order_relaxed))?1:0;
    };

    std::thread poster([&]{
        for(int i=0;i<100&&!sse_connected.load(std::memory_order_relaxed)&&!interrupted;i++){
#ifdef _WIN32
            Sleep(15);
#else
            usleep(15000);
#endif
        }
        JsonPtr pbody(obj());
        put(pbody.get(),"prompt",str(prompt.c_str()));
        long pst=0;
        attach_http("POST",base_url+"/api/sessions/"+session_id+"/prompt",token,json_str(pbody.get()),pst);
        if(pst<200||pst>=300)ctx.done.store(true,std::memory_order_relaxed);
    });

    CurlRequest sreq(sse.get());
    curl_easy_setopt(sse.get(),CURLOPT_URL,events_url.c_str());
    curl_easy_setopt(sse.get(),CURLOPT_HTTPHEADER,hdrs.get());
    curl_easy_setopt(sse.get(),CURLOPT_CONNECTTIMEOUT_MS,5000L);
    curl_easy_setopt(sse.get(),CURLOPT_TIMEOUT_MS,300000L);
    curl_easy_setopt(sse.get(),CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(sse.get(),CURLOPT_HEADERFUNCTION,sse_hdr_cb);
    curl_easy_setopt(sse.get(),CURLOPT_HEADERDATA,&sse_connected);
    curl_easy_setopt(sse.get(),CURLOPT_WRITEFUNCTION,sse_writer);
    curl_easy_setopt(sse.get(),CURLOPT_WRITEDATA,&ctx);
    curl_easy_setopt(sse.get(),CURLOPT_XFERINFOFUNCTION,sse_prog);
    curl_easy_setopt(sse.get(),CURLOPT_XFERINFODATA,&ctx);
    curl_easy_setopt(sse.get(),CURLOPT_NOPROGRESS,0L);
    curl_easy_perform(sse.get());
    sse_connected=true;
    if(poster.joinable())poster.join();

    if(json_out){
        JsonPtr out(obj());
        put(out.get(),"session_id",str(session_id.c_str()));
        put(out.get(),"status",str(ctx.final_status.empty()?"failed":ctx.final_status.c_str()));
        put(out.get(),"reply",str(ctx.reply.c_str()));
        put(out.get(),"tokens",json_object_new_int64(ctx.tokens));
        puts(json_str(out.get()).c_str());
    }
    return (ctx.final_status=="completed"||ctx.final_status=="plan_ready")?0:1;
}
