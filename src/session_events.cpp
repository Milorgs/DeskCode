#include "session_events.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace session_events {
namespace {
std::string absolute(const App &app,const char *path){
    if(!*path)return {};
    return path_text(fs_path(app.root)/fs_path(path));
}
J *text_content(std::string_view text){
    J *item=obj(),*inner=obj();
    put(item,"type",str("content"));
    put(inner,"type",str("text"));
    put(inner,"text",json_object_new_string_len(text.data(),static_cast<int>(text.size())));
    put(item,"content",inner);
    return item;
}
J *chunk(const char *kind,std::string_view text){
    J *update=obj(),*content=obj();
    put(update,"sessionUpdate",str(kind));
    put(content,"type",str("text"));
    put(content,"text",json_object_new_string_len(text.data(),static_cast<int>(text.size())));
    put(update,"content",content);
    return update;
}
bool edit_tool(std::string_view name){
    return name=="edit_file"||name=="multi_edit"||name=="write_file";
}
bool shell_tool(std::string_view name){
    return name=="run_shell"||name=="shell_output"||name=="shell_kill";
}
// The last limit bytes, starting on a character boundary.
std::string tail(std::string text,size_t limit,bool &cut){
    cut=text.size()>limit;
    if(!cut)return text;
    size_t start=text.size()-limit;
    while(start<text.size()&&(static_cast<unsigned char>(text[start])&0xc0)==0x80)start++;
    return text.substr(start);
}

// Lines of a text; the last one is told apart when it has no newline, so a
// change that only adds or drops the final newline still shows.
struct Lines {
    std::vector<std::string_view> text;
    bool final_newline=true;
};
Lines split_lines(std::string_view text){
    Lines out;
    size_t start=0;
    while(start<text.size()){
        const size_t end=text.find('\n',start);
        if(end==std::string_view::npos){
            out.text.push_back(text.substr(start));
            out.final_newline=false;
            break;
        }
        out.text.push_back(text.substr(start,end-start));
        start=end+1;
    }
    return out;
}
enum Op:unsigned char {Equal,Delete,Insert};
// Myers' O(ND) shortest edit script over line ids. Gives up (empty, false)
// past max_d edits; callers then show the middle as replaced.
bool myers(const std::vector<int> &a,const std::vector<int> &b,int max_d,std::vector<Op> &ops){
    const int n=static_cast<int>(a.size()),m=static_cast<int>(b.size());
    std::vector<std::vector<int>> trace;
    int final_d=-1;
    for(int d=0;d<=std::min(max_d,n+m)&&final_d<0;d++){
        std::vector<int> v(static_cast<size_t>(2*d+1));
        const std::vector<int> *previous=d?&trace.back():nullptr;
        auto at_prev=[&](int k){return (*previous)[static_cast<size_t>(k+d-1)];};
        for(int k=-d;k<=d;k+=2){
            int x;
            if(!d)x=0;
            else if(k==-d||(k!=d&&at_prev(k-1)<at_prev(k+1)))x=at_prev(k+1);
            else x=at_prev(k-1)+1;
            int y=x-k;
            while(x<n&&y<m&&a[static_cast<size_t>(x)]==b[static_cast<size_t>(y)]){x++;y++;}
            v[static_cast<size_t>(k+d)]=x;
            if(x>=n&&y>=m){final_d=d;break;}
        }
        trace.push_back(std::move(v));
    }
    if(final_d<0)return false;
    ops.clear();
    int x=n,y=m;
    for(int d=final_d;d>0;d--){
        const auto &previous=trace[static_cast<size_t>(d-1)];
        auto at_prev=[&](int k){return previous[static_cast<size_t>(k+d-1)];};
        const int k=x-y;
        const bool down=k==-d||(k!=d&&at_prev(k-1)<at_prev(k+1));
        const int prev_k=down?k+1:k-1;
        const int prev_x=at_prev(prev_k),prev_y=prev_x-prev_k;
        const int mid_x=down?prev_x:prev_x+1,mid_y=mid_x-k;
        while(x>mid_x&&y>mid_y){ops.push_back(Equal);x--;y--;}
        ops.push_back(down?Insert:Delete);
        x=prev_x;y=prev_y;
    }
    while(x>0&&y>0){ops.push_back(Equal);x--;y--;}
    std::reverse(ops.begin(),ops.end());
    return true;
}
// Edit script for two texts: common ends trimmed, the middle by Myers or,
// when that would take too long, as one replaced block.
std::vector<Op> edit_script(const Lines &old_lines,const Lines &new_lines){
    // Line ids; the last line without a newline gets a distinct id.
    std::unordered_map<std::string_view,int> ids;
    auto id_of=[&](const Lines &lines,size_t i){
        auto [it,inserted]=ids.try_emplace(lines.text[i],static_cast<int>(ids.size()));
        (void)inserted;
        const bool bare=i+1==lines.text.size()&&!lines.final_newline;
        return it->second*2+(bare?1:0);
    };
    std::vector<int> a(old_lines.text.size()),b(new_lines.text.size());
    for(size_t i=0;i<a.size();i++)a[i]=id_of(old_lines,i);
    for(size_t i=0;i<b.size();i++)b[i]=id_of(new_lines,i);
    size_t prefix=0;
    while(prefix<a.size()&&prefix<b.size()&&a[prefix]==b[prefix])prefix++;
    size_t suffix=0;
    while(suffix<a.size()-prefix&&suffix<b.size()-prefix&&a[a.size()-1-suffix]==b[b.size()-1-suffix])suffix++;
    std::vector<int> mid_a(a.begin()+static_cast<std::ptrdiff_t>(prefix),a.end()-static_cast<std::ptrdiff_t>(suffix));
    std::vector<int> mid_b(b.begin()+static_cast<std::ptrdiff_t>(prefix),b.end()-static_cast<std::ptrdiff_t>(suffix));
    std::vector<Op> middle;
    if(!myers(mid_a,mid_b,1500,middle)){
        middle.assign(mid_a.size(),Delete);
        middle.insert(middle.end(),mid_b.size(),Insert);
    }
    std::vector<Op> ops(prefix,Equal);
    ops.insert(ops.end(),middle.begin(),middle.end());
    ops.insert(ops.end(),suffix,Equal);
    return ops;
}
bool shows_as_text(std::string_view text){
    return text.find('\0')==std::string_view::npos&&valid_utf8(text);
}
}

std::string clip(std::string text,size_t limit){
    for(char &c:text)if(c=='\n'||c=='\r'||c=='\t')c=' ';
    if(text.size()>limit){
        size_t cut=limit;
        while(cut>0&&(static_cast<unsigned char>(text[cut])&0xc0)==0x80)cut--;
        text.resize(cut);
        text+="…";
    }
    return text;
}

std::string strip_ansi(std::string_view text){
    std::string out;
    out.reserve(text.size());
    for(size_t i=0;i<text.size();){
        if(text[i]!='\033'){out+=text[i++];continue;}
        i++;
        if(i<text.size()&&text[i]=='['){
            // CSI: parameters and intermediates, then one final byte.
            i++;
            while(i<text.size()&&!(text[i]>=0x40&&text[i]<=0x7e))i++;
            if(i<text.size())i++;
        }else if(i<text.size()&&text[i]==']'){
            // OSC, ended by BEL or ST.
            i++;
            while(i<text.size()&&text[i]!='\a'&&!(text[i]=='\033'&&i+1<text.size()&&text[i+1]=='\\'))i++;
            if(i<text.size())i+=text[i]=='\a'?1:2;
        }else if(i<text.size())i++;
    }
    return out;
}

const char *tool_kind(std::string_view name){
    if(name=="read_file"||name=="list_files"||name=="code_outline"||name=="lsp"||name=="desktop_snapshot"||name=="desktop_screenshot"||name=="shell_output")return "read";
    if(name=="search_text"||name=="web_search")return "search";
    if(edit_tool(name))return "edit";
    if(name=="run_shell"||name=="shell_kill")return "execute";
    if(name=="web_fetch")return "fetch";
    if(name=="delegate_research"||name=="delegate_task"||name=="subagent_output"||name=="todo_write"||name=="submit_plan"||name=="skill")return "think";
    return "other";
}

std::string tool_title(std::string_view name,J *args){
    const std::string path=sget(args,"path");
    if(name=="read_file")return "Read "+path;
    if(name=="list_files")return "List "+path;
    if(name=="code_outline")return "Outline "+path;
    if(name=="search_text")return "Search \""+clip(sget(args,"query"),60)+"\" in "+path;
    if(name=="edit_file"||name=="multi_edit")return "Edit "+path;
    if(name=="write_file")return "Write "+path;
    if(name=="run_shell")return clip(sget(args,"command"),120);
    if(name=="web_fetch")return "Fetch "+clip(sget(args,"url"),100);
    if(name=="web_search")return "Search the web: "+clip(sget(args,"query"),80);
    if(name=="delegate_research")return "Research: "+clip(sget(args,"question"),80);
    if(name=="delegate_task")return "Subagent ("+std::string(*sget(args,"agent")?sget(args,"agent"):"coder")+"): "+clip(sget(args,"prompt"),72);
    if(name=="subagent_output")return std::string("Await ")+sget(args,"agent_id");
    if(name=="todo_write")return "Update plan";
    if(name=="submit_plan")return "Submit plan";
    if(name=="lsp")return std::string("LSP ")+sget(args,"action")+" "+path;
    if(name=="skill")return std::string("Use skill ")+sget(args,"name");
    if(name=="shell_output")return std::string("Check ")+sget(args,"shell_id");
    if(name=="shell_kill")return std::string("Stop ")+sget(args,"shell_id");
    if(name.starts_with("desktop_"))return "Desktop: "+std::string(name.substr(8));
    if(name.starts_with("mcp_"))return "MCP tool";
    return std::string(name);
}

const char *risk_class(std::string_view tool,int operation){
    if(edit_tool(tool))return "edit";
    if(tool=="run_shell"||tool=="delegate_task"||tool.starts_with("mcp_"))return "execute";
    if(tool=="web_fetch"||tool=="web_search")return "network";
    if(tool.starts_with("desktop_"))return "desktop";
    if(operation==static_cast<int>(Operation::FileEdit))return "edit";
    if(operation==static_cast<int>(Operation::Shell))return "execute";
    if(tool_kind(tool)==std::string_view("read")||tool_kind(tool)==std::string_view("search"))return "read";
    return "other";
}

J *message_chunk(std::string_view text){return chunk("agent_message_chunk",text);}
J *thought_chunk(std::string_view text){return chunk("agent_thought_chunk",text);}

J *plan_update(J *todos){
    J *update=obj(),*entries=arr();
    put(update,"sessionUpdate",str("plan"));
    for(size_t i=0;i<alen(todos);i++){
        J *entry=obj();
        put(entry,"content",str(sget(at(todos,i),"content")));
        put(entry,"priority",str("medium"));
        put(entry,"status",str(sget(at(todos,i),"status")));
        add(entries,entry);
    }
    put(update,"entries",entries);
    return update;
}

J *mode_update(const char *mode){
    J *update=obj();
    put(update,"sessionUpdate",str("current_mode_update"));
    put(update,"currentModeId",str(mode));
    return update;
}

J *permission_options(int operation){
    J *options=arr();
    auto option=[&](const char *option_id,const char *name,const char *kind){
        J *entry=obj();
        put(entry,"optionId",str(option_id));
        put(entry,"name",str(name));
        put(entry,"kind",str(kind));
        add(options,entry);
    };
    option("allow","Allow","allow_once");
    if(operation==static_cast<int>(Operation::Shell))option("allow_always","Always allow commands like this in this session","allow_always");
    else if(operation==static_cast<int>(Operation::FileEdit))option("allow_always","Always allow file edits in this session","allow_always");
    option("reject","Reject","reject_once");
    return options;
}

DiffStat diff_stat(std::string_view before,std::string_view after){
    DiffStat stat;
    for(Op op:edit_script(split_lines(before),split_lines(after))){
        if(op==Delete)stat.removed++;
        else if(op==Insert)stat.added++;
    }
    return stat;
}

std::string unified_diff(std::string_view before,std::string_view after,const std::string &path,
                         bool before_exists,bool after_exists,size_t context,size_t max_bytes,bool *truncated){
    if(truncated)*truncated=false;
    std::string out="--- "+(before_exists?"a/"+path:std::string("/dev/null"))+"\n+++ "+(after_exists?"b/"+path:std::string("/dev/null"))+"\n";
    if(!shows_as_text(before)||!shows_as_text(after)){
        if(before!=after)out+="Binary files differ\n";
        return out;
    }
    const Lines old_lines=split_lines(before),new_lines=split_lines(after);
    const std::vector<Op> ops=edit_script(old_lines,new_lines);
    // Position of each op in both texts.
    struct Step {Op op;size_t a,b;};
    std::vector<Step> steps;
    steps.reserve(ops.size());
    size_t a=0,b=0;
    for(Op op:ops){
        steps.push_back({op,a,b});
        if(op!=Insert)a++;
        if(op!=Delete)b++;
    }
    const auto no_newline=[&](const Lines &lines,size_t index){
        return index+1==lines.text.size()&&!lines.final_newline;
    };
    size_t i=0;
    while(i<steps.size()){
        while(i<steps.size()&&steps[i].op==Equal)i++;
        if(i==steps.size())break;
        size_t start=i>context?i-context:0,end=i;
        // Extend over changes separated by at most 2*context equal lines.
        for(;;){
            while(end<steps.size()&&steps[end].op!=Equal)end++;
            size_t gap=end;
            while(gap<steps.size()&&steps[gap].op==Equal&&gap-end<=2*context)gap++;
            if(gap<steps.size()&&steps[gap].op!=Equal&&gap-end<=2*context){end=gap;continue;}
            end=std::min(steps.size(),end+context);
            break;
        }
        size_t old_count=0,new_count=0;
        for(size_t k=start;k<end;k++){
            if(steps[k].op!=Insert)old_count++;
            if(steps[k].op!=Delete)new_count++;
        }
        const size_t old_start=old_count?steps[start].a+1:steps[start].a;
        const size_t new_start=new_count?steps[start].b+1:steps[start].b;
        char header[96];
        snprintf(header,sizeof header,"@@ -%zu,%zu +%zu,%zu @@\n",old_start,old_count,new_start,new_count);
        out+=header;
        for(size_t k=start;k<end;k++){
            const Step &step=steps[k];
            if(step.op==Equal){
                out+=' ';out.append(old_lines.text[step.a]);out+='\n';
                if(no_newline(old_lines,step.a))out+="\\ No newline at end of file\n";
            }else if(step.op==Delete){
                out+='-';out.append(old_lines.text[step.a]);out+='\n';
                if(no_newline(old_lines,step.a))out+="\\ No newline at end of file\n";
            }else{
                out+='+';out.append(new_lines.text[step.b]);out+='\n';
                if(no_newline(new_lines,step.b))out+="\\ No newline at end of file\n";
            }
            if(out.size()>max_bytes)break;
        }
        if(out.size()>max_bytes){
            size_t cut=max_bytes;
            while(cut>0&&(static_cast<unsigned char>(out[cut])&0xc0)==0x80)cut--;
            out.resize(cut);
            if(!out.empty()&&out.back()!='\n')out+='\n';
            out+="\\ Diff truncated\n";
            if(truncated)*truncated=true;
            break;
        }
        i=end;
    }
    return out;
}

FileText read_file_text(const std::string &path,size_t limit){
    FileText file;
    std::error_code error;
    const auto status=fs::symlink_status(fs_path(path),error);
    file.exists=!error&&fs::exists(status);
    if(!file.exists||!fs::is_regular_file(status))return file;
    size_t length=0;
    std::unique_ptr<char,decltype(&free)> bytes(read_bytes(path.c_str(),limit,&length),free);
    if(!bytes)return file;
    std::string_view text(bytes.get(),length);
    if(!shows_as_text(text))return file;
    file.text.assign(text);
    file.shown=true;
    return file;
}

J *ToolTracker::started(const char *id,const char *name,J *args){
    current=id?id:"";
    current_tool=name?name:"";
    current_input.reset(args?copy(args):nullptr);
    Pending &entry=pending[current];
    entry=Pending{};
    entry.started=monotime();
    J *update=obj();
    put(update,"sessionUpdate",str("tool_call"));
    put(update,"toolCallId",str(current.c_str()));
    put(update,"title",str(tool_title(current_tool,args).c_str()));
    put(update,"kind",str(tool_kind(current_tool)));
    put(update,"status",str("in_progress"));
    put(update,"rawInput",args?copy(args):obj());
    // The tool's own name, so clients can label calls in their language.
    J *meta=obj();
    put(meta,"tool",str(current_tool.c_str()));
    put(update,"_meta",meta);
    if(*sget(args,"path")){
        char resolved[PATH_MAX];
        const bool valid_path=resolve_file(&app,sget(args,"path"),resolved)==0;
        const std::string shown_path=valid_path?std::string(resolved):absolute(app,sget(args,"path"));
        J *locations=arr(),*location=obj();
        put(location,"path",str(shown_path.c_str()));
        if(iget(args,"line",0)>0)put(location,"line",json_object_new_int(iget(args,"line",0)));
        add(locations,location);
        put(update,"locations",locations);
        if(valid_path&&edit_tool(current_tool)){
            entry.path=resolved;
            entry.before=read_file_text(resolved,EDIT_FILE_LIMIT);
        }
    }
    return update;
}

std::vector<JsonPtr> ToolTracker::finished(const char *id,const char *name,J *args,J *result){
    std::vector<JsonPtr> updates;
    const std::string call=id?id:"";
    const std::string_view tool=name?name:"";
    Pending entry;
    if(auto found=pending.find(call);found!=pending.end()){entry=std::move(found->second);pending.erase(found);}
    const bool failed=tool_failed(result);
    J *update=obj(),*content=arr(),*meta=obj();
    put(update,"sessionUpdate",str("tool_call_update"));
    put(update,"toolCallId",str(call.c_str()));
    put(update,"status",str(failed?"failed":"completed"));
    if(entry.started>0)put(meta,"duration_ms",json_object_new_int64(static_cast<int64_t>((monotime()-entry.started)*1000)));
    if(failed){
        add(content,text_content(*sget(result,"error")?sget(result,"error"):"The operation failed."));
        if(bget(result,"denied"))put(meta,"denied",json_object_new_boolean(1));
    }else if(edit_tool(tool)){
        char resolved[PATH_MAX];
        std::string path=entry.path;
        if(path.empty()&&resolve_file(&app,sget(args,"path"),resolved)==0)path=resolved;
        const std::string shown=path.empty()?absolute(app,sget(args,"path")):path;
        const FileText after=path.empty()?FileText{}:read_file_text(path,EDIT_FILE_LIMIT);
        // A path that did not resolve before the call had no file there yet.
        const bool before_known=entry.before.shown||!entry.before.exists;
        if(before_known&&after.shown){
            const DiffStat stat=diff_stat(entry.before.text,after.text);
            put(meta,"added",json_object_new_int64(static_cast<int64_t>(stat.added)));
            put(meta,"removed",json_object_new_int64(static_cast<int64_t>(stat.removed)));
            if(entry.before.text.size()<=FILE_LIMIT&&after.text.size()<=FILE_LIMIT){
                J *diff=obj();
                put(diff,"type",str("diff"));
                put(diff,"path",str(shown.c_str()));
                put(diff,"oldText",entry.before.exists?json_object_new_string_len(entry.before.text.data(),static_cast<int>(entry.before.text.size())):nullptr);
                put(diff,"newText",json_object_new_string_len(after.text.data(),static_cast<int>(after.text.size())));
                add(content,diff);
            }else{
                // Large files: the unified diff alone keeps the message small.
                std::string rel=path_text(fs_path(shown).lexically_relative(fs_path(app.root)));
                bool cut=false;
                add(content,text_content(unified_diff(entry.before.text,after.text,rel.empty()?shown:rel,entry.before.exists,true,3,65536,&cut)));
                put(meta,"truncated",json_object_new_boolean(1));
            }
        }else{
            add(content,text_content("The file changed; it is too large or not text, so no diff is shown."));
            put(meta,"truncated",json_object_new_boolean(1));
        }
        if(*sget(result,"diagnostics_summary"))add(content,text_content(sget(result,"diagnostics_summary")));
    }else if(shell_tool(tool)){
        bool cut=false;
        const std::string output=tail(sget(result,"output"),8000,cut);
        const bool running=bget(result,"running");
        const std::string head=running?"running in background "+std::string(sget(result,"shell_id"))
            :"exit code "+std::to_string(iget(result,"exit_code",0));
        add(content,text_content(head+(output.empty()?"":"\n"+output)));
        if(running)put(meta,"running",json_object_new_boolean(1));
        else put(meta,"exit_code",json_object_new_int(iget(result,"exit_code",0)));
        if(cut||bget(result,"truncated"))put(meta,"truncated",json_object_new_boolean(1));
    }else if(tool=="todo_write"){
        updates.emplace_back(plan_update(app.todos));
    }else if(tool=="submit_plan"){
        updates.emplace_back(message_chunk(sget(args,"plan")));
    }
    if(alen(content))put(update,"content",content);
    else json_object_put(content);
    if(json_object_object_length(meta))put(update,"_meta",meta);
    else json_object_put(meta);
    updates.emplace_back(update);
    if(call==current)clear();
    return updates;
}

void ToolTracker::clear(){
    current.clear();
    current_tool.clear();
    current_input.reset();
}

J *transcript_entries(J *messages,size_t limit){
    // Outcome of each tool call, from the tool messages that answer them.
    std::map<std::string,bool> failed;
    for(size_t i=0;i<alen(messages);i++){
        J *message=at(messages,i);
        if(strcmp(sget(message,"role"),"tool"))continue;
        JsonPtr result(json_tokener_parse(sget(message,"content")));
        failed[sget(message,"tool_call_id")]=tool_failed(result.get());
    }
    J *entries=arr();
    auto push=[&](J *entry){
        add(entries,entry);
        if(alen(entries)>limit)json_object_array_del_idx(entries,0,1);
    };
    // A discussion's notes and its conclusion come back as one entry.
    J *table=nullptr;
    std::string turn;
    for(size_t i=0;i<alen(messages);i++){
        J *message=at(messages,i);
        const std::string_view role=sget(message,"role");
        if(role=="user"&&*sget(message,"_member")&&get(message,"_round")){
            const int round=json_object_get_int(get(message,"_round"));
            if(!table){
                table=obj();
                put(table,"role",str("discussion"));
                put(table,"turn_id",str(turn.c_str()));
                put(table,"members",arr());
                put(table,"statements",arr());
                put(table,"conclusion",str(""));
                put(table,"status",str("cancelled"));
                push(table);
            }
            put(table,"rounds",json_object_new_int(round));
            J *seats=get(table,"members");
            bool seated=false;
            for(size_t k=0;k<alen(seats);k++)seated=seated||!strcmp(sget(at(seats,k),"id"),sget(message,"_member"));
            if(!seated){
                J *seat=obj();
                put(seat,"id",str(sget(message,"_member")));
                put(seat,"name",str(sget(message,"_author")));
                add(seats,seat);
            }
            J *said=obj();
            put(said,"round",json_object_new_int(round));
            put(said,"member_id",str(sget(message,"_member")));
            put(said,"name",str(sget(message,"_author")));
            put(said,"text",str(member_note_text(message).c_str()));
            put(said,"status",str("done"));
            add(get(table,"statements"),said);
            continue;
        }
        if(table){
            J *open=table;
            table=nullptr;
            if(role=="assistant"&&bget(message,"_conclusion")){
                put(open,"conclusion",str(sget(message,"content")));
                put(open,"status",str("done"));
                continue;
            }
        }
        if(role=="user"&&*sget(message,"_member")){
            // A member's reply rides in the main context as a user message.
            const std::string text=member_note_text(message);
            if(text.empty())continue;
            J *entry=obj();
            put(entry,"role",str("assistant"));
            put(entry,"text",str(text.c_str()));
            put(entry,"author",str(sget(message,"_member")));
            put(entry,"author_name",str(sget(message,"_author")));
            if(*sget(message,"_verdict"))put(entry,"verdict",str(sget(message,"_verdict")));
            push(entry);
        }else if(role=="user"){
            const std::string text=user_message_text(message);
            if(text.empty())continue;
            J *entry=obj();
            put(entry,"role",str("user"));
            put(entry,"text",str(text.c_str()));
            if(*sget(message,"_turn"))put(entry,"turn_id",str(sget(message,"_turn")));
            turn=sget(message,"_turn");
            push(entry);
        }else if(role=="assistant"){
            J *content=get(message,"content");
            std::string text;
            if(json_object_is_type(content,json_type_string))text=json_object_get_string(content);
            else for(size_t k=0;k<alen(content);k++){
                J *block=at(content,k);
                if(strcmp(sget(block,"type"),"text")||!*sget(block,"text"))continue;
                if(!text.empty())text+='\n';
                text+=sget(block,"text");
            }
            if(!text.empty()){
                J *entry=obj();
                put(entry,"role",str("assistant"));
                put(entry,"text",str(text.c_str()));
                push(entry);
            }
            J *calls=get(message,"tool_calls");
            for(size_t k=0;k<alen(calls);k++){
                J *call=at(calls,k),*fn=get(call,"function");
                const char *name=sget(fn,"name");
                JsonPtr args(parse_tool_arguments(sget(fn,"arguments")));
                J *entry=obj();
                put(entry,"role",str("tool"));
                put(entry,"tool_call_id",str(sget(call,"id")));
                put(entry,"name",str(name));
                put(entry,"title",str(tool_title(name,args.get()).c_str()));
                put(entry,"kind",str(tool_kind(name)));
                auto outcome=failed.find(sget(call,"id"));
                put(entry,"status",str(outcome==failed.end()?"pending":outcome->second?"failed":"completed"));
                push(entry);
            }
        }
    }
    return entries;
}
}
