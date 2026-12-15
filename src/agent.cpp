#include "desk.hpp"
#include "tasks.hpp"
#include "mcp.hpp"
#include "ui.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <unistd.h>
#include <termios.h>
#endif
#include <ctype.h>
#include <algorithm>
#include <map>
#include <set>
void reset_session(App *a){
    a->session_revision++;
    json_object_put(a->messages);
    a->messages=arr();
    a->context_percent=-1;
    a->state="等待任务";
}

// A conversation's context as another model can read it. Everything said and
// done stays; only what the old model alone can read goes. Anthropic thinking
// blocks are signed for the model that wrote them, so assistant turns keep
// their text and tool calls. Tool call ids keep to characters and a length
// every provider accepts (Kimi's "functions.read:0" is no valid Anthropic id),
// renamed alike in each call and the results that answer it.
J *context_for_model(J *messages){
    J *out=arr();
    std::set<std::string> taken;
    std::map<std::string,std::string> turn;
    auto fresh_id=[&](const std::string &id){
        std::string clean;
        for(const char ch:id)clean+=isalnum(static_cast<unsigned char>(ch))||ch=='_'||ch=='-'?ch:'_';
        if(clean.empty())clean="call";
        if(clean.size()>40)clean.resize(40);
        std::string unique=clean;
        for(int n=2;taken.contains(unique);n++)unique=clean.substr(0,32)+"_"+std::to_string(n);
        taken.insert(unique);
        return unique;
    };
    for(size_t i=0;i<alen(messages);i++){
        J *m=copy(at(messages,i));
        json_object_object_del(m,"_anthropic_content");
        const char *role=sget(m,"role");
        if(!strcmp(role,"assistant")){
            turn.clear();
            J *calls=get(m,"tool_calls");
            for(size_t k=0;k<alen(calls);k++){
                J *call=at(calls,k);
                const std::string id=sget(call,"id"),renamed=fresh_id(id);
                turn.emplace(id,renamed);
                put(call,"id",str(renamed.c_str()));
            }
        }else if(!strcmp(role,"tool")){
            const std::string id=sget(m,"tool_call_id");
            auto found=turn.find(id);
            put(m,"tool_call_id",str((found!=turn.end()?found->second:fresh_id(id)).c_str()));
        }
        add(out,m);
    }
    return out;
}

void carry_context(App &app){
    J *next=context_for_model(app.messages);
    json_object_put(app.messages);
    app.messages=next;
    // The share of a different window is unknown until the next request.
    app.context_percent=-1;
}

static size_t json_bytes(J *value){
    if(!value)return 4;
    size_t length=0;
    json_object_to_json_string_length(value,JSON_C_TO_STRING_PLAIN,&length);
    return length;
}

static bool image_block(J *block){
    return !strncmp(sget(block,"type"),"image",5);
}

// A provider bills an image at roughly a thousand tokens whatever its base64
// length, so charging the payload would compact on the first screenshot and
// price a dozen of them like a library of books.
static constexpr size_t IMAGE_BYTES=8192;
// Newest tool results keep their detail: summarising them would leave the model
// blind to the state it just inspected.
static constexpr size_t FRESH_RESULTS=3;
// Newest screenshots stay attached, older ones become a note. The budget does
// the real trimming; this only keeps a request from carrying megabytes.
static constexpr size_t FRESH_IMAGES=3;
static constexpr size_t MIN_CONTEXT_LIMIT=16384;

// Windows of models whose provider lists them without one. Endpoint matches
// the base URL exactly or as a prefix followed by '/'.
struct KnownWindow {std::string_view endpoint,model;int tokens;};
static constexpr KnownWindow KNOWN_WINDOWS[]={
    {"https://api.deepseek.com","deepseek-flash",1048576},
    {"https://api.deepseek.com","deepseek-v4-flash",1048576},
    {"https://api.deepseek.com","deepseek-v4-pro",1048576},
};
static constexpr int DEFAULT_CONTEXT_WINDOW=200000;

int model_context_window(J *config){
    int window=iget(config,"context_window",0);
    if(window<=0)window=iget(config,"reported_context_window",0);
    if(window>0)return window;
    const std::string_view endpoint=sget(config,"base_url"),model=sget(config,"model");
    for(const auto &known:KNOWN_WINDOWS){
        const bool same_endpoint=endpoint==known.endpoint
            ||(endpoint.starts_with(known.endpoint)&&endpoint[known.endpoint.size()]=='/');
        if(same_endpoint&&model==known.model)return known.tokens;
    }
    return DEFAULT_CONTEXT_WINDOW;
}

// Without a measurement two bytes per token is safe for CJK text, which costs
// the most tokens per byte. A measured ratio may raise that (English and code
// run near four) but never lowers it, and a margin covers drift between turns.
static constexpr double DEFAULT_BYTES_PER_TOKEN=2.0;
static constexpr double MAX_BYTES_PER_TOKEN=4.0;
static constexpr double RATIO_MARGIN=0.85;
// Small requests are dominated by provider-side framing and say little.
static constexpr std::uint64_t MIN_CALIBRATION_TOKENS=2000;

static std::string context_model_key(J *config){
    return std::string(sget(config,"base_url"))+'\n'+sget(config,"model");
}

void observe_prompt_tokens(App &app,size_t request_bytes,std::uint64_t prompt_tokens){
    if(prompt_tokens<MIN_CALIBRATION_TOKENS||!request_bytes)return;
    const std::string key=context_model_key(app.config);
    if(app.context_model!=key){
        app.context_model=key;
        app.context_bytes_per_token=0;
    }
    const double measured=static_cast<double>(request_bytes)/static_cast<double>(prompt_tokens);
    // Smooth so one unusual request (a large paste in another script) does
    // not swing the budget.
    app.context_bytes_per_token=app.context_bytes_per_token>0
        ?app.context_bytes_per_token*0.7+measured*0.3:measured;
}

static double bytes_per_token(const App &app){
    if(app.context_bytes_per_token<=0||app.context_model!=context_model_key(app.config))return DEFAULT_BYTES_PER_TOKEN;
    return std::clamp(app.context_bytes_per_token*RATIO_MARGIN,DEFAULT_BYTES_PER_TOKEN,MAX_BYTES_PER_TOKEN);
}

static size_t context_limit(const App &app);
size_t request_byte_limit(const App &app){return context_limit(app);}

static size_t context_limit(const App &app){
    static const size_t override_bytes=[]()->size_t{
        const char *value=env_value("DESK_CONTEXT_BYTES");
        if(!value||!*value)return 0;
        char *end=nullptr;
        long long parsed=strtoll(value,&end,10);
        if(*end||parsed<static_cast<long long>(MIN_CONTEXT_LIMIT))return 0;
        return static_cast<size_t>(std::min<long long>(parsed,RESPONSE_LIMIT));
    }();
    if(override_bytes)return override_bytes;

    const int window=model_context_window(app.config);
    // Use a conservative byte estimate for mixed text, code and JSON. Leave
    // room for the requested output and for tokenizer differences.
    const size_t tokens=static_cast<size_t>(window);
    const size_t output=static_cast<size_t>(std::clamp(iget(app.config,"max_tokens",4096),1,65536));
    const size_t reserve=output+tokens/20;
    const size_t input=tokens>reserve?tokens-reserve:0;
    const auto bytes=static_cast<size_t>(static_cast<double>(input)*bytes_per_token(app));
    return std::clamp(bytes,size_t{1},static_cast<size_t>(RESPONSE_LIMIT));
}

// Tool results carry their blocks inside a JSON string, so the cost estimate
// looks at the parsed form to find the payload worth billing flat.
static size_t message_bytes(J *message){
    size_t bytes=json_bytes(message);
    J *blocks=get(message,"content");
    JsonPtr parsed;
    if(!json_object_is_type(blocks,json_type_array)){
        if(strcmp(sget(message,"role"),"tool"))return bytes;
        const char *raw_content=sget(message,"content");
        if(!strstr(raw_content,"\"image"))return bytes;
        parsed.reset(json_tokener_parse(raw_content));
        blocks=get(parsed.get(),"content");
        if(!json_object_is_type(blocks,json_type_array))return bytes;
    }
    for(size_t i=0;i<alen(blocks);++i){
        J *block=at(blocks,i);
        if(!image_block(block))continue;
        size_t length=json_bytes(block);
        if(length>IMAGE_BYTES)bytes-=length-IMAGE_BYTES;
    }
    return bytes;
}

static size_t messages_sum_bytes(J *messages){
    size_t total=0;
    for(size_t i=0;i<alen(messages);++i)total+=message_bytes(at(messages,i));
    return total;
}

size_t context_request_bytes(J *messages,J *tools){
    return messages_sum_bytes(messages)+(tools?json_bytes(tools):0);
}

static std::string excerpt(std::string_view text,size_t limit){
    if(text.size()<=limit)return std::string(text);
    while(limit>0&&(static_cast<unsigned char>(text[limit])&0xc0)==0x80)--limit;
    return std::string(text.substr(0,limit))+"…";
}

// Limit documentation carried with large tool catalogs without changing the
// argument schema used by the model or the tool dispatcher.
static void compact_tool_descriptions(J *schema,size_t description_limit){
    if(!json_object_is_type(schema,json_type_object))return;
    const std::string_view text=sget(schema,"description");
    if(text.size()>description_limit)put(schema,"description",str(excerpt(text,description_limit).c_str()));
    for(const char *key:{"properties","patternProperties","$defs","definitions","dependentSchemas"}){
        J *children=get(schema,key);
        if(!json_object_is_type(children,json_type_object))continue;
        json_object_object_foreach(children,name,child){
            (void)name;
            compact_tool_descriptions(child,description_limit);
        }
    }
    for(const char *key:{"items","prefixItems","anyOf","allOf","oneOf","not","if","then","else",
                        "additionalProperties","propertyNames","contains","unevaluatedProperties","unevaluatedItems"}){
        J *child=get(schema,key);
        if(json_object_is_type(child,json_type_array)){
            for(size_t i=0;i<alen(child);++i)compact_tool_descriptions(at(child,i),description_limit);
        }else compact_tool_descriptions(child,description_limit);
    }
}

static void fit_tool_descriptions(const App &app,J *tools){
    const size_t target=std::min<size_t>(TOOL_SCHEMA_BUDGET,context_limit(app)/2);
    if(json_bytes(tools)<=target)return;
    for(size_t i=0;i<alen(tools);++i){
        J *function=get(at(tools,i),"function");
        const std::string_view description=sget(function,"description");
        if(description.size()>1200)put(function,"description",str(excerpt(description,1200).c_str()));
        compact_tool_descriptions(get(function,"parameters"),320);
    }
}

// Text from tools or the model printed to the terminal: cut on a character
// boundary and without control bytes, so it cannot split UTF-8 or drive the
// terminal (colour codes in command output are dropped as well).
static std::string printable(std::string_view text,size_t limit){
    std::string cut=excerpt(text,limit),shown;
    shown.reserve(cut.size());
    for(size_t i=0;i<cut.size();i++){
        const auto c=static_cast<unsigned char>(cut[i]);
        if(c==0x1b&&i+1<cut.size()&&cut[i+1]=='['){
            i+=2;
            while(i<cut.size()&&!(cut[i]>='@'&&cut[i]<='~'))i++;
            continue;
        }
        if((c<32&&c!='\n'&&c!='\t')||c==127)continue;
        shown+=static_cast<char>(c);
    }
    return valid_utf8(shown)?shown:std::string();
}
static std::string tool_excerpt_parsed(J *result,const char *fallback,size_t limit){
    J *blocks=get(result,"content");
    if(!json_object_is_type(blocks,json_type_array))return excerpt(fallback,limit);
    std::string summary;
    bool omitted_image=false;
    for(size_t i=0;i<alen(blocks);++i){
        J *block=at(blocks,i);
        omitted_image|=image_block(block);
        if(!strcmp(sget(block,"type"),"text")&&summary.size()<limit){
            summary+=excerpt(sget(block,"text"),limit-summary.size());
            summary+='\n';
        }
    }
    if(omitted_image){
        summary+="[Image omitted to fit context. If visual detail is still needed, request a smaller screenshot with a reduced resolution or byte limit.]";
    }
    return summary;
}

static std::string tool_excerpt(const char *content,size_t limit){
    JsonPtr result(json_tokener_parse(content));
    return tool_excerpt_parsed(result.get(),content,limit);
}

static J *compact_message(J *message,bool fresh=false){
    const char *content=sget(message,"content");
    if(fresh||strcmp(sget(message,"role"),"tool")||strlen(content)<=8192)return copy(message);

    JsonPtr original(json_tokener_parse(content)),result(obj());
    put(result.get(),"context_compacted",json_object_new_boolean(true));
    put(result.get(),"summary",str(tool_excerpt_parsed(original.get(),content,8192).c_str()));
    if(tool_failed(original.get())){
        const char *error=sget(original.get(),"error");
        put(result.get(),"error",str(*error?excerpt(error,512).c_str():"The tool reported a failure."));
    }
    J *shortened=copy(message);
    put(shortened,"content",str(json_object_to_json_string_ext(result.get(),JSON_C_TO_STRING_PLAIN)));
    return shortened;
}

static std::string recap(J *messages,size_t begin,size_t end){
    std::string notes;
    const size_t recent=std::max(begin,end>8?end-8:0);
    for(size_t i=recent;i>begin;--i){
        J *message=at(messages,i-1);
        if(!strcmp(sget(message,"role"),"user")){
            notes+="user: "+excerpt(user_message_text(message),720)+"\n";
            break;
        }
    }
    for(size_t i=recent;i<end;++i){
        J *message=at(messages,i);
        std::string_view role=sget(message,"role");
        notes+=std::string(role)+": ";
        if(role=="tool"){
            notes+=tool_excerpt(sget(message,"content"),360);
        }else if(role=="user"){
            notes+=excerpt(user_message_text(message),360);
        }else{
            notes+=excerpt(sget(message,"content"),360);
            J *calls=get(message,"tool_calls");
            for(size_t j=0;j<std::min<size_t>(alen(calls),2);++j){
                J *function=get(at(calls,j),"function");
                notes+=" "+excerpt(sget(function,"name"),80)+" "+excerpt(sget(function,"arguments"),160);
            }
        }
        notes+='\n';
    }
    return notes;
}

static void append_recap(J *messages,const std::string &notes,bool model_summary=false){
    if(notes.empty())return;
    J *request=obj(),*summary=obj();
    put(request,"role",str("user"));
    put(request,"content",str("Carry forward a summary of the preceding context."));
    put(summary,"role",str("assistant"));
    const std::string content=(model_summary
        ?"Context summary:\n"
        :"Automatic context summary. The following are excerpts of prior requests and tool observations. Verify state before repeating any operation.\n")+notes;
    put(summary,"content",str(content.c_str()));
    add(messages,request);
    add(messages,summary);
}

static void append_messages(J *dest,J *source,size_t start=0){
    for(size_t i=start;i<alen(source);++i)add(dest,copy(at(source,i)));
}

// A trimmed request keeps a recap in front of it, unless that recap itself
// pushes the request back over the budget.
static J *with_recap(App *a,J *body,size_t first,size_t tools_bytes,size_t &body_bytes){
    if(!first)return body;
    const std::string notes=recap(a->messages,0,first);
    if(notes.empty())return body;
    JsonPtr original(body);
    JsonPtr recap_only(arr());
    append_recap(recap_only.get(),notes);
    const size_t recap_bytes=messages_sum_bytes(recap_only.get());
    if(tools_bytes+body_bytes+recap_bytes>context_limit(*a))return original.release();
    body_bytes+=recap_bytes;
    append_messages(recap_only.get(),original.get());
    return recap_only.release();
}

// An older screenshot costs tokens on every later request while the newest views
// answer the question being asked. Older ones become a note the model can act
// on instead of megabytes of base64 it cannot read.
static bool strip_stale_images(J *messages){
    size_t kept=0;
    bool modified=false;
    for(size_t i=alen(messages);i>0;--i){
        J *message=at(messages,i-1);
        const char *role=sget(message,"role");
        if(!strcmp(role,"user")){
            J *blocks=get(message,"content");
            if(!json_object_is_type(blocks,json_type_array))continue;
            bool images=false;
            for(size_t j=0;j<alen(blocks);++j)images|=image_block(at(blocks,j));
            if(!images||kept++<FRESH_IMAGES)continue;
            for(size_t j=0;j<alen(blocks);++j){
                J *block=at(blocks,j);
                if(!image_block(block))continue;
                json_object_object_del(block,"data");
                json_object_object_del(block,"source");
                json_object_object_del(block,"image_url");
                put(block,"type",str("text"));
                put(block,"text",str("[Image omitted from an earlier step.]"));
                modified=true;
            }
            continue;
        }
        if(strcmp(role,"tool"))continue;
        const char *raw_content=sget(message,"content");
        if(!strstr(raw_content,"\"image"))continue;
        JsonPtr parsed(json_tokener_parse(raw_content));
        J *blocks=get(parsed.get(),"content");
        if(!json_object_is_type(blocks,json_type_array))continue;
        bool images=false;
        for(size_t j=0;j<alen(blocks);++j)images|=image_block(at(blocks,j));
        if(!images||kept++<FRESH_IMAGES)continue;
        for(size_t j=0;j<alen(blocks);++j){
            J *block=at(blocks,j);
            if(!image_block(block))continue;
            json_object_object_del(block,"data");
            json_object_object_del(block,"source");
            json_object_object_del(block,"image_url");
            put(block,"type",str("text"));
            put(block,"text",str("[Image omitted from an earlier step. Take a fresh screenshot if that view is still needed.]"));
            modified=true;
        }
        put(message,"content",str(json_object_to_json_string_ext(parsed.get(),JSON_C_TO_STRING_PLAIN)));
    }
    return modified;
}

static J *compact_context(App *a,size_t tools_bytes,size_t first,size_t &out_body_bytes){
    const size_t end=alen(a->messages);
    const size_t limit=context_limit(*a);
    // The newest results keep their detail for as long as the budget allows.
    std::vector<char> fresh(end-first,0);
    for(size_t i=end,kept=0;i>first&&kept<FRESH_RESULTS;--i){
        if(!strcmp(sget(at(a->messages,i-1),"role"),"tool")){
            fresh[i-1-first]=1;
            ++kept;
        }
    }
    auto build=[&](bool detailed){
        JsonPtr body(arr());
        for(size_t i=first;i<end;++i)add(body.get(),compact_message(at(a->messages,i),detailed&&fresh[i-first]));
        return body;
    };

    JsonPtr kept=build(true);
    size_t kept_bytes=messages_sum_bytes(kept.get());
    if(tools_bytes+kept_bytes<=limit){
        out_body_bytes=kept_bytes;
        return with_recap(a,kept.release(),first,tools_bytes,out_body_bytes);
    }
    // Still too big: summarise every result, newest ones included. Their images
    // become notes, so the model keeps the shape of what it saw.
    JsonPtr terse=build(false);
    const size_t terse_count=alen(terse.get());
    std::vector<size_t> terse_used(terse_count+1,0);
    for(size_t i=0;i<terse_count;++i)terse_used[i+1]=terse_used[i]+message_bytes(at(terse.get(),i));
    if(tools_bytes+terse_used[terse_count]<=limit){
        out_body_bytes=terse_used[terse_count];
        return with_recap(a,terse.release(),first,tools_bytes,out_body_bytes);
    }

    // Drop complete groups of calls and results from the front of this turn.
    // The latest user request stays intact even if all tool groups must be dropped.
    for(size_t start=1;start<terse_count;){
        ++start;
        while(start<terse_count&&!strcmp(sget(at(terse.get(),start),"role"),"tool"))++start;
        JsonPtr candidate(arr());
        append_recap(candidate.get(),recap(terse.get(),1,start));
        const size_t recap_bytes=messages_sum_bytes(candidate.get());
        const size_t remaining_bytes=terse_used[1]+(terse_used[terse_count]-terse_used[start]);
        if(tools_bytes+recap_bytes+remaining_bytes<=limit){
            out_body_bytes=recap_bytes+remaining_bytes;
            add(candidate.get(),copy(at(terse.get(),0)));
            append_messages(candidate.get(),terse.get(),start);
            return candidate.release();
        }
    }
    return nullptr;
}

J *context(App *a,J *tools,bool *compacted,size_t *used_bytes){
    const size_t tools_bytes=json_bytes(tools),limit=context_limit(*a);
    auto attach_guide=[&](J *selected,size_t body_bytes)->J*{
        if(!selected){if(used_bytes)*used_bytes=0;return nullptr;}
        if(!a->subagent){
            std::string guide=load_project_guide(*a);
            if(!guide.empty()){
                JsonPtr sys(obj());
                put(sys.get(),"role",str("system"));
                put(sys.get(),"content",str(guide.c_str()));
                const size_t sys_bytes=message_bytes(sys.get());
                if(sys_bytes+body_bytes+tools_bytes<=limit){
                    body_bytes+=sys_bytes;
                    JsonPtr with_guide(arr());
                    add(with_guide.get(),sys.release());
                    append_messages(with_guide.get(),selected);
                    json_object_put(selected);
                    selected=with_guide.release();
                }
            }
        }
        if(used_bytes)*used_bytes=body_bytes+tools_bytes;
        return selected;
    };
    if(compacted)*compacted=false;
    const size_t n=alen(a->messages);
    size_t first=n;
    for(size_t i=0;i<n;i++)if(!strcmp(sget(at(a->messages,i),"role"),"user"))first=i;
    if(first==n)return attach_guide(copy(a->messages),messages_sum_bytes(a->messages));

    // Bill every message once, then walk back through whole turns while the
    // request still fits: the budget decides what is sent, not a turn count.
    std::vector<size_t> used(n+1,0);
    for(size_t i=0;i<n;++i)used[i+1]=used[i]+message_bytes(at(a->messages,i));
    auto fits=[&](size_t start){return used[n]-used[start]+tools_bytes<=limit;};

    if(!fits(first)){
        size_t compact_body=0;
        J *selected=compact_context(a,tools_bytes,first,compact_body);
        if(selected){
            if(compacted)*compacted=true;
        }else if(tools_bytes*2>=limit){
            // The tool definitions alone fill half the window, so a shorter
            // request would not help: the model is too small for agent work.
            char message[sizeof a->error];
            snprintf(message,sizeof message,tr("当前模型的上下文窗口只有 %d 词元，放不下工具定义和本轮输入。请换用上下文更大的模型，或在模型设置中调大上下文窗口。"),model_context_window(a->config));
            seterr(a,message);
        }else seterr(a,tr("压缩历史后，本轮输入与工具定义仍超出上下文预算。请缩短当前输入或减少附件。"));
        return attach_guide(selected,compact_body);
    }

    // Try shortening bulky tool output before dropping an earlier turn.
    size_t start=first,total=used[n]-used[first]+tools_bytes;
    std::vector<JsonPtr> shortened(first);
    while(start>0){
        size_t previous=start;
        for(size_t i=start;i>0;i--)if(!strcmp(sget(at(a->messages,i-1),"role"),"user")){previous=i-1;break;}
        if(previous==start)break;
        size_t turn_bytes=used[start]-used[previous];
        if(turn_bytes>limit-total){
            turn_bytes=0;
            for(size_t i=previous;i<start;++i){
                shortened[i].reset(compact_message(at(a->messages,i)));
                turn_bytes+=message_bytes(shortened[i].get());
            }
            if(turn_bytes>limit-total)break;
        }
        total+=turn_bytes;
        start=previous;
    }

    JsonPtr history(arr());
    for(size_t i=start;i<n;++i){
        if(i<first&&shortened[i])add(history.get(),shortened[i].release());
        else add(history.get(),copy(at(a->messages,i)));
    }
    size_t body_bytes=total-tools_bytes;
    if(strip_stale_images(history.get()))body_bytes=messages_sum_bytes(history.get());
    J *wrapped=with_recap(a,history.release(),start,tools_bytes,body_bytes);
    if(compacted&&start>0)*compacted=true;
    return attach_guide(wrapped,body_bytes);
}

enum class ModelPhase { Thinking, Compacting };

class ThinkingProgress {
    App &app;
public:
    explicit ThinkingProgress(App &value,ModelPhase phase=ModelPhase::Thinking):app(value){
        app.thinking=true;
        app.thinking_started=monotime();
        task_event(app,phase==ModelPhase::Compacting?'s':'t');
    }
    ~ThinkingProgress(){app.thinking=false;task_event(app,'e');progress_clear(&app);}
};

// The current request stays in its original form and the transcript has
// already received it. Only replace the history sent to the model.
static bool auto_summarize_history(App *app,J *tools,size_t &current){
    if(app->subagent||current<2)return false;
    const size_t tools_bytes=json_bytes(tools);
    const size_t limit=context_limit(*app);
    if(tools_bytes+messages_sum_bytes(app->messages)<limit*9/10)return false;
    J *request=at(app->messages,current);
    if(tools_bytes+message_bytes(request)>=limit)return false;
    ThinkingProgress activity(*app,ModelPhase::Compacting);
    progress(app,tr("正在压缩上下文…"));
    std::string notes;
    const bool model_summary=summarize_context(*app,app->messages,current,notes);
    if(app_cancelled(app))return false;
    app->error[0]=0;
    if(!model_summary)notes=recap(app->messages,0,current);
    JsonPtr compacted(arr());
    append_recap(compacted.get(),notes,model_summary);
    if(!alen(compacted.get()))return false;
    if(tools_bytes+messages_sum_bytes(compacted.get())+message_bytes(request)>limit)return false;
    current=alen(compacted.get());
    add(compacted.get(),copy(request));
    json_object_put(app->messages);
    app->messages=compacted.release();
    history_checkpoint(*app,alen(app->messages));
    return true;
}

J *parse_tool_arguments(const char *text){
    size_t length=strlen(text);
    if(length>TOOL_ARGUMENTS_LIMIT||!valid_utf8(std::string_view(text,length)))return nullptr;
    // json-c 0.18's STRICT string check treats non-ASCII signed chars as
    // controls. Feed it equivalent Unicode escapes while keeping strict JSON.
    std::string portable;
    portable.reserve(length);
    auto unit=[&](uint32_t code){
        constexpr char hex[]="0123456789abcdef";
        portable+="\\u";
        for(int shift=12;shift>=0;shift-=4)portable+=hex[(code>>shift)&0xf];
    };
    for(size_t i=0;i<length;){
        auto c=static_cast<unsigned char>(text[i]);
        if(c<0x80){portable+=text[i++];continue;}
        size_t width=c<0xe0?2:c<0xf0?3:4;
        uint32_t code=c&((1u<<(7-width))-1);
        for(size_t k=1;k<width;k++)code=(code<<6)|(static_cast<unsigned char>(text[i+k])&0x3f);
        if(code<=0xffff)unit(code);
        else {code-=0x10000;unit(0xd800+(code>>10));unit(0xdc00+(code&0x3ff));}
        i+=width;
    }
    struct json_tokener *tok=json_tokener_new();
    json_tokener_set_flags(tok,JSON_TOKENER_STRICT);
    J *args=json_tokener_parse_ex(tok,portable.c_str(),static_cast<int>(portable.size())+1);
    bool valid=json_tokener_get_error(tok)==json_tokener_success&&json_object_is_type(args,json_type_object);
    size_t end=json_tokener_get_parse_end(tok);
    for(size_t i=end;i<portable.size();i++)if(!isspace(static_cast<unsigned char>(portable[i])))valid=false;
    json_tokener_free(tok);
    if(!valid){json_object_put(args);return NULL;}
    return args;
}
static int validate_calls(App *a,J *calls){
    if(calls&&!json_object_is_type(calls,json_type_array)){
        seterr(a,tr("工具调用不是数组。"));
        return -1;
    }
    if(alen(calls)>12){
        seterr(a,tr("单轮工具数量过多。"));
        return -1;
    }
    for(size_t i=0;i<alen(calls);i++){
        J *call=at(calls,i),*f=get(call,"function");
        J *raw=get(f,"arguments");
        if(!*sget(call,"id")||!*sget(f,"name")||!json_object_is_type(raw,json_type_string)||static_cast<size_t>(json_object_get_string_len(raw))!=strlen(sget(f,"arguments"))){
            seterr(a,tr("工具调用格式无效。"));
            return -1;
        }
        J *args=parse_tool_arguments(sget(f,"arguments"));
        if(!args){
            seterr(a,tr("工具参数不是完整的 JSON 对象，本轮操作未执行。"));
            return -1;
        }
        json_object_put(args);
        for(size_t k=0;k<i;k++)if(!strcmp(sget(at(calls,k),"id"),sget(call,"id"))){
            seterr(a,tr("工具编号重复，未执行本轮操作。"));
            return -1;
        }
    }
    return 0;
}
static void tool_result(App *a,const char *id,J *r){
    J *m=obj();
    put(m,"role",str("tool"));
    put(m,"tool_call_id",str(id));
    put(m,"content",str(json_object_to_json_string_ext(r,JSON_C_TO_STRING_PLAIN)));
    add(a->messages,m);
}
static void pending(App *a,J *calls,size_t start){
    for(size_t k=start;k<alen(calls);k++){
        J *r=err(tr("任务已中止，此操作未确认执行；继续前重新检查状态。"));
        tool_result(a,sget(at(calls,k),"id"),r);
        json_object_put(r);
    }
}
static bool mutation(const char *name){
    return !strcmp(name,"write_file")||!strcmp(name,"edit_file")||!strcmp(name,"multi_edit")||!strcmp(name,"desktop_action")||!strcmp(name,"desktop_set_text");
}
static const char *domain(const char *name){
    if(!strcmp(name,"read_file")||!strcmp(name,"write_file")||!strcmp(name,"edit_file")||!strcmp(name,"multi_edit"))return "file";
    if(!strncmp(name,"desktop_",8))return "desktop";
    return name;
}
/* A successful unrelated read must not erase a failed command or write. */
struct FailedOperation {
    std::string kind,target,intended_digest;
    bool mutation;
};
struct Observation {
    std::string name;
    JsonPtr args,result;
    int count=1;
};
static bool readonly_probe(const char *name){
    return !strcmp(name,"read_file")||!strcmp(name,"list_files")||!strcmp(name,"search_text")
        ||!strcmp(name,"code_outline")||!strcmp(name,"delegate_research")||!strcmp(name,"web_fetch")||!strcmp(name,"web_search")
        ||!strcmp(name,"shell_output")||mcp_readonly_tool(name);
}
static void recovery(App *a,std::vector<FailedOperation> &unresolved,const char *name,J *args,J *result,bool failed){
    const char *kind=domain(name),*target=sget(args,"path");
    char full[PATH_MAX];
    if(!strcmp(name,"run_shell"))target=sget(args,"command");
    else if(!strcmp(name,"shell_output")&&*sget(result,"command")){
        kind="run_shell";
        target=sget(result,"command");
    }else if(*target&&!resolve_file(a,target,full))target=full;
    // Starting a background retry is not evidence that the command succeeded.
    if(!strcmp(kind,"run_shell")&&bget(result,"running"))return;
    auto matches=[&](const FailedOperation &entry){return entry.kind==kind&&entry.target==target;};
    if(!failed){
        std::erase_if(unresolved,[&](const FailedOperation &entry){
            if(matches(entry)&&(!entry.mutation||mutation(name)))return true;
            // Exploratory read/list/search misses are resolved once workspace
            // exploration or editing moves forward; failed mutations and shell
            // commands still require explicit recovery.
            if(!entry.mutation&&(entry.kind=="file"||entry.kind=="list_files"||entry.kind=="search_text")
               &&(readonly_probe(name)||mutation(name)))return true;
            return false;
        });
        return;
    }
    const char *digest=!strcmp(kind,"file")&&mutation(name)?sget(result,"intended_sha256"):"";
    for(auto &entry:unresolved){
        if(matches(entry)){
            if(mutation(name))entry.intended_digest=digest;
            entry.mutation=entry.mutation||mutation(name);
            return;
        }
    }
    unresolved.push_back({kind,target,digest,mutation(name)});
}
static bool repeated(std::vector<Observation> &seen,const char *name,J *args,J *result){
    if((mutation(name)||!strcmp(name,"run_shell"))&&!tool_failed(result)){
        /* Changes invalidate old observations, so a post-edit read is fresh. */
        seen.clear();
        return false;
    }
    for(auto &entry:seen){
        if(entry.name!=name||!json_object_equal(entry.args.get(),args))continue;
        entry.count=json_object_equal(entry.result.get(),result)?entry.count+1:1;
        entry.result.reset(copy(result));
        return entry.count>=3;
    }
    seen.push_back({name,JsonPtr(copy(args)),JsonPtr(copy(result))});
    return false;
}
static void show_call(const char *name,J *args){
    const char *label=!strcmp(name,"read_file")?tr("读取文件"):!strcmp(name,"list_files")?tr("查看目录"):
        !strcmp(name,"search_text")?tr("搜索文本"):!strcmp(name,"code_outline")?tr("代码大纲"):
        !strcmp(name,"delegate_research")?tr("调研代码库"):!strcmp(name,"web_fetch")?tr("读取网页"):
        !strcmp(name,"web_search")?tr("联网搜索"):!strcmp(name,"multi_edit")?tr("批量修改文件"):
        !strcmp(name,"edit_file")?tr("修改文件"):!strcmp(name,"write_file")?tr("写入文件"):
        !strcmp(name,"run_shell")?tr("执行命令"):!strcmp(name,"desktop_snapshot")?tr("读取桌面"):
        !strcmp(name,"desktop_screenshot")?tr("截取桌面"):!strcmp(name,"todo_write")?tr("更新任务清单"):
        !strcmp(name,"submit_plan")?tr("提交计划"):!strcmp(name,"shell_output")?tr("查看后台命令"):
        !strcmp(name,"shell_kill")?tr("停止后台命令"):!strcmp(name,"lsp")?tr("语言服务分析"):
        !strcmp(name,"skill")?tr("加载技能"):!strcmp(name,"delegate_task")?tr("委派子代理"):
        !strcmp(name,"subagent_output")?tr("查看子代理结果"):!strncmp(name,"mcp_",4)?tr("调用 MCP 工具"):tr("操作桌面");
    const char *target=*sget(args,"path")?sget(args,"path"):!strcmp(name,"run_shell")?sget(args,"command"):
        !strcmp(name,"delegate_research")?sget(args,"question"):!strcmp(name,"delegate_task")?sget(args,"prompt"):
        *sget(args,"agent_id")?sget(args,"agent_id"):!strcmp(name,"web_fetch")?sget(args,"url"):
        !strcmp(name,"web_search")?sget(args,"query"):*sget(args,"shell_id")?sget(args,"shell_id"):sget(args,"app");
    const int width=std::max(24,terminal_columns()-6);
    std::string head=std::string(ui_bullet())+" "+label;
    if(*target){
        std::string inner=ui_clip(target,std::max(8,width-ui_width(head)-2));
        head+="("+inner+")";
    }
    printf("%s\n",ui_paint(Tone::Accent,ui_clip(head,width)).c_str());
    if(!strcmp(name,"search_text"))printf(tr("  查找：%s\n"),printable(sget(args,"query"),256).c_str());
    fflush(stdout);
}
static void show_result(const char *name,J *r,double elapsed){
    bool failed=tool_failed(r);
    std::string detail;
    char text[512];
    if(*sget(r,"error")){detail=" · ";detail.append(sget(r,"error"));}
    else if(*sget(r,"shell_id")&&bget(r,"running")){
        snprintf(text,sizeof text,tr(" · 后台运行中 %s"),sget(r,"shell_id"));
        detail=text;
    }
    else if(!strcmp(name,"run_shell")){
        snprintf(text,sizeof text,tr(" · 退出码 %d%s"),iget(r,"exit_code",0),bget(r,"timed_out")?tr(" · 超时"):"");
        detail=text;
    }
    else if(get(r,"written"))detail=tr(" · 已回读核对");
    else if(!strcmp(name,"read_file")||!strcmp(name,"web_fetch")){
        snprintf(text,sizeof text,tr(" · %d 字节"),json_object_get_string_len(get(r,"content")));
        detail=text;
    }
    else if(!strcmp(name,"search_text")){
        snprintf(text,sizeof text,tr(" · %zu 条匹配%s"),alen(get(r,"matches")),bget(r,"truncated")?tr(" · 结果有截断"):"");
        detail=text;
    }
    else if(!strcmp(name,"list_files")){
        snprintf(text,sizeof text,tr(" · %zu 项"),alen(get(r,"entries")));
        detail=text;
    }
    else if(!strcmp(name,"code_outline")){
        snprintf(text,sizeof text,tr(" · %zu 个符号"),alen(get(r,"symbols")));
        detail=text;
    }
    else if(!strcmp(name,"delegate_research")||!strcmp(name,"delegate_task")||!strcmp(name,"subagent_output")){
        if(bget(r,"running"))snprintf(text,sizeof text,tr(" · 后台运行中 %s"),sget(r,"agent_id"));
        else snprintf(text,sizeof text,tr(" · %d 步"),iget(r,"steps",0));
        detail=text;
    }
    else if(!strcmp(name,"web_search")){
        snprintf(text,sizeof text,tr(" · %zu 条结果"),alen(get(r,"results")));
        detail=text;
    }
    else if(!strcmp(name,"desktop_screenshot")){
        detail=tr(" · 已附带截图");
    }
    else if(get(r,"accepted"))detail=tr(" · 等待重新读取核对");
    char timing[48];
    snprintf(timing,sizeof timing," · %.1fs",elapsed);
    std::string line=std::string("  ")+ui_result()+"  ";
    line+=failed?tr("失败"):tr("完成");
    line+=detail;
    line+=timing;
    printf("%s\n",ui_paint(failed?Tone::Error:Tone::Dim,ui_clip(line,std::max(24,terminal_columns()-6))).c_str());
    if(!strcmp(name,"run_shell")&&*sget(r,"output")){
        const char *output=sget(r,"output");
        printf("%s\n",printable(output,1600).c_str());
        if(strlen(output)>1600||bget(r,"truncated"))puts(tr("  …输出已截断，模型可见工具返回的输出片段。"));
    }
}
static const char *activity(const char *name){
    if(!strncmp(name,"mcp_",4))return tr("正在调用 MCP 工具…");
    if(!strcmp(name,"read_file"))return tr("正在读取文件…");
    if(!strcmp(name,"list_files"))return tr("正在查看目录…");
    if(!strcmp(name,"search_text"))return tr("正在搜索…");
    if(!strcmp(name,"code_outline"))return tr("正在分析代码结构…");
    if(!strcmp(name,"delegate_research"))return tr("正在调研代码库…");
    if(!strcmp(name,"web_fetch"))return tr("正在读取网页…");
    if(!strcmp(name,"web_search"))return tr("正在联网搜索…");
    if(!strcmp(name,"desktop_screenshot"))return tr("正在截取桌面…");
    if(!strcmp(name,"write_file")||!strcmp(name,"edit_file")||!strcmp(name,"multi_edit"))return tr("正在编辑文件…");
    if(!strcmp(name,"run_shell"))return tr("正在执行命令…");
    if(!strcmp(name,"todo_write"))return tr("正在更新任务清单…");
    if(!strcmp(name,"submit_plan"))return tr("正在整理计划…");
    if(!strcmp(name,"shell_output")||!strcmp(name,"shell_kill"))return tr("正在查看后台命令…");
    if(!strcmp(name,"lsp"))return tr("正在分析代码结构…");
    if(!strcmp(name,"skill"))return tr("正在加载技能…");
    if(!strcmp(name,"delegate_task")||!strcmp(name,"subagent_output"))return tr("正在运行子代理…");
    return tr("正在操作桌面…");
}
#ifndef _WIN32
// Queued typing stays in the terminal input buffer while progress is drawn.
// An approval prompt temporarily lets Readline render its own input line.
struct OperationEcho {
    struct termios saved{};bool changed=false;
    explicit OperationEcho(const App &app){
        if(app.task_events<0&&isatty(STDIN_FILENO)&&isatty(STDOUT_FILENO)&&!tcgetattr(STDIN_FILENO,&saved)){
            struct termios mode=saved;mode.c_lflag&=~ECHO;
#ifdef IUTF8
            mode.c_iflag|=IUTF8;
#endif
            changed=!tcsetattr(STDIN_FILENO,TCSANOW,&mode);
        }
    }
    ~OperationEcho(){if(changed)tcsetattr(STDIN_FILENO,TCSANOW,&saved);}
};
#endif
void print_turn_footer(const App &app,double started,int rc,bool cancelled){
    const char *outcome=rc==0?tr("完成"):cancelled||!strcmp(app.state,"已取消")?tr("已停止"):tr("未完成");
    std::string line="  "+std::string(tr("用时"))+" "+elapsed_label(monotime()-started);
    if(app.task_tokens){
        char tokens[64];
        snprintf(tokens,sizeof tokens,tr(" · %s 词元"),token_label(app.task_tokens).c_str());
        line+=tokens;
    }
    if(app.turn_usage.priced)line+=" · "+usage_cost_label(app.config,app.turn_usage.cost);
    line+=" · ";line+=app.plan_submitted?tr("计划待批准"):outcome;
    const bool emphasize_summary=rc==0&&env_value("DESK_CONTRAST_NUMBERS");
    const Tone tone=rc!=0?Tone::Warning:emphasize_summary?Tone::Accent:Tone::Dim;
    printf("\n%s\n",ui_paint(tone,line,emphasize_summary).c_str());
    fflush(stdout);
}
int run_task(App *a,const char *task){
    if(!a->subagent&&parallel_request(task))return run_parallel(*a,task);
#ifndef _WIN32
    OperationEcho input_echo(*a);
#endif
    std::unique_ptr<ResourceLock> desktop_lock;
    if(a->desktop){
        desktop_lock=std::make_unique<ResourceLock>(*a,true);
        if(!desktop_lock->acquired()){seterr(a,tr("桌面资源等待已取消、被占用或无法加锁；请返回对应对话处理已有操作。"));a->state=app_cancelled(a)?"已取消":"失败";return -1;}
    }
    if(!a->messages)reset_session(a);
    if(!a->subagent){
        char tid[33];
        id_string(tid);
        a->turn_id=a->next_turn_id.empty()?std::string(tid):a->next_turn_id;
        a->next_turn_id.clear();
        a->approval_feedback.clear();
        prune_workspace_cache(*a);
    }
    size_t history_start=alen(a->messages);
    {
        J *request=prepare_user_message(a,task);
        // Checkpoints find the turn of a request by this id; internal keys
        // never reach the provider.
        if(!a->turn_id.empty())put(request,"_turn",str(a->turn_id.c_str()));
        add(a->messages,request);
    }
    history_checkpoint(*a,history_start);
    a->state="执行中";
    a->error[0]=0;
    a->task_tokens=0;
    a->turn_usage=TokenUsage{};
    a->plan_submitted=false;
    a->approval_unavailable=false;
    const double task_started=monotime();
    if(!mcp_prepare(*a)){a->state="失败";return -1;}
    JsonPtr tool_owner(schemas(a));
    J *tools=tool_owner.get();
    fit_tool_descriptions(*a,tools);
    std::vector<FailedOperation> unresolved;
    std::vector<Observation> seen;
    int rc=-1;
    bool announced_compaction=auto_summarize_history(a,tools,history_start),desktop_unverified=false;
    if(announced_compaction&&!a->quiet_human)puts(tr("已压缩上下文，继续当前任务。"));
    std::string_view last_activity;
    const char *reply_marker=a->conversation_id.empty()?"":ui_assistant_marker(ui_color());
    // Chat replies hang under the "● " marker; one-shot output stays flush.
    const int reply_indent=*reply_marker?2:0;
    // Headless runs keep the reply off the human stream entirely.
    const bool quiet_reply=a->reply_out||a->json_output||a->quiet_human;
    for(std::uint64_t step=1;!app_cancelled(a);++step){
        if(a->max_steps>0&&step>static_cast<std::uint64_t>(a->max_steps))break;
        bool compacted=false;
        size_t used=0;
        J *history=context(a,tools,&compacted,&used);
        if(!history)break;
        {
            // Rounded up so any content shows at least 1%.
            const size_t limit=context_limit(*a);
            a->context_percent=static_cast<int>(std::min<size_t>(100,(used*100+limit-1)/limit));
            task_context(*a,a->context_percent);
        }
        if(compacted&&!announced_compaction){
            progress_clear(a);
            if(!a->quiet_human)puts(tr("已压缩上下文，继续当前任务。"));
            announced_compaction=true;
        }
        J *reply=nullptr;
        bool streamed=false;
        std::unique_ptr<MarkdownStream> markdown;
        {
            ThinkingProgress thinking(*a);
            if(a->verbose){
                if(a->max_steps>0)printf(tr("[%d/%d] 正在请求模型…\n"),static_cast<int>(step),a->max_steps);
                else puts(tr("正在请求模型…"));
            }
            else progress(a,tr("正在思考…"));
            fflush(stdout);
            // Print text as it arrives; the first chunk clears the "thinking"
            // row and opens the reply so the transcript fills in live.
            if(!quiet_reply)a->stream_text=[a,&streamed,&last_activity,&markdown,reply_marker,reply_indent](const std::string &part){
                if(!streamed){
                    streamed=true;
                    last_activity={};
                    progress_clear(a);
                    putchar('\n');
                    fputs(reply_marker,stdout);
                    markdown=std::make_unique<MarkdownStream>(ui_color(),reply_indent);
                }
                fputs(markdown->feed(part).c_str(),stdout);
                fflush(stdout);
            };
            const size_t chunks_before=a->streamed_chunks;
            reply=api_complete(a,a->config,history,tools);
            a->stream_text=nullptr;
            if(markdown){fputs(markdown->finish().c_str(),stdout);fflush(stdout);}
            if(reply&&a->on_assistant_text&&*sget(reply,"content"))
                a->on_assistant_text(sget(reply,"content"),a->streamed_chunks!=chunks_before);
        }
        json_object_put(history);
        if(!reply)break;
        J *calls=get(reply,"tool_calls");
        if(validate_calls(a,calls)){
            json_object_put(reply);
            break;
        }
        if(!alen(calls)){
            std::erase_if(unresolved,[&](const FailedOperation &entry){
                return file_matches_digest(a,entry.target,entry.intended_digest);
            });
            if(!unresolved.empty()||desktop_unverified){
                seterr(a,desktop_unverified?tr("桌面操作尚未重新读取核对，任务未确认完成。"):tr("仍有未恢复的操作失败，任务未确认完成；可继续描述需求或要求诊断。"));
                json_object_put(reply);
                break;
            }
            if(!*sget(reply,"content")){
                seterr(a,tr("模型未返回操作或回答。"));
                json_object_put(reply);
                break;
            }
            progress_clear(a);
            if(quiet_reply){
                if(a->reply_out){
                    fputs(sget(reply,"content"),a->reply_out);
                    fputc('\n',a->reply_out);
                    fflush(a->reply_out);
                }
            }
            else if(streamed)putchar('\n');
            else printf("%s%s\n",reply_marker,ui_markdown(sget(reply,"content"),reply_indent).c_str());
            add(a->messages,reply);
            a->state="本轮结束";
            rc=0;
            break;
        }
        add(a->messages,reply);
        if(streamed)putchar('\n');
        else if(a->verbose&&*sget(reply,"content"))printf("%s%s\n",reply_marker,ui_markdown(sget(reply,"content"),reply_indent).c_str());
        for(size_t i=0;i<alen(calls);i++){
            J *call=at(calls,i),*fn=get(call,"function");
            if(app_cancelled(a)){
                pending(a,calls,i);
                goto done;
            }
            const char *name=sget(fn,"name");
            J *args=parse_tool_arguments(sget(fn,"arguments"));
            if(a->verbose)show_call(name,args);
            else {
                const char *label=activity(name);
                if(!a->conversation_worker||last_activity!=label)progress(a,label);
                last_activity=label;
            }
            double tool_started=monotime();
            if(a->on_tool_start)a->on_tool_start(sget(call,"id"),name,args);
            J *result=tool_call(a,name,args);
            if(a->on_tool_end)a->on_tool_end(sget(call,"id"),name,args,result);
            a->progress_line=false;
            bool denied=bget(result,"denied");
            bool failed=tool_failed(result);
            // A refusal with a reason steers the model instead of ending the
            // turn; the declined operation is not left to recover.
            const bool steered=denied&&*sget(result,"user_feedback");
            if(repeated(seen,name,args,result)){
                put(result,"recovery_hint",str(tr("相同调用已三次返回相同结果。改用其他工具或参数，或先修复导致失败的条件。")));
            }
            if(!steered)recovery(a,unresolved,name,args,result,failed);
            if(failed&&get(result,"exit_code")&&(!strcmp(name,"run_shell")||!strcmp(name,"shell_output")))
                put(result,"recovery_hint",str(tr("请先排查失败原因，修复后重新运行原命令并核对退出码。")));
            a->error[0]=0;
            if(!failed&&!strncmp(name,"desktop_",8)){
                if(mutation(name))desktop_unverified=true;
                else if(!strcmp(name,"desktop_screenshot")||*sget(args,"app"))desktop_unverified=false;
            }
            if(a->verbose)show_result(name,result,monotime()-tool_started);
            else if(failed&&!a->quiet_human){
                progress_clear(a);
                if(*sget(result,"error"))fprintf(stderr,"%s\n",sget(result,"error"));
                else fprintf(stderr,tr("操作失败（退出码 %d）。\n"),iget(result,"exit_code",-1));
            }
            if(a->trace){
                J *entry=obj();
                put(entry,"name",str(name));
                const char *target=*sget(args,"path")?sget(args,"path"):!strcmp(name,"run_shell")?sget(args,"command"):
                    !strcmp(name,"delegate_research")?sget(args,"question"):!strcmp(name,"delegate_task")?sget(args,"prompt"):
                    *sget(args,"agent_id")?sget(args,"agent_id"):!strcmp(name,"web_fetch")?sget(args,"url"):
                    !strcmp(name,"web_search")?sget(args,"query"):sget(args,"app");
                if(*target)put(entry,"target",str(excerpt(target,240).c_str()));
                put(entry,"ok",json_object_new_boolean(!failed));
                if(failed&&*sget(result,"error"))put(entry,"error",str(excerpt(sget(result,"error"),240).c_str()));
                add(a->trace,entry);
            }
            tool_result(a,sget(call,"id"),result);
            if(!failed&&!strcmp(name,"todo_write")&&!quiet_reply){
                progress_clear(a);
                fputs(todo_render(a->todos,ui_color()).c_str(),stdout);
                fflush(stdout);
            }
            const bool plan_ready=!failed&&!strcmp(name,"submit_plan");
            const std::string plan_text=plan_ready?sget(args,"plan"):"";
            json_object_put(args);
            json_object_put(result);
            if(plan_ready){
                // The plan closes the turn as the assistant's reply, so the
                // transcript and the next request read naturally.
                pending(a,calls,i+1);
                J *reply_message=obj();
                put(reply_message,"role",str("assistant"));
                put(reply_message,"content",str(plan_text.c_str()));
                add(a->messages,reply_message);
                progress_clear(a);
                if(quiet_reply){
                    if(a->reply_out){fputs(plan_text.c_str(),a->reply_out);fputc('\n',a->reply_out);fflush(a->reply_out);}
                }else{
                    printf("\n%s\n",ui_paint(Tone::Accent,std::string("  ")+tr("计划（等待批准）"),true).c_str());
                    printf("%s%s\n",reply_marker,ui_markdown(plan_text,reply_indent).c_str());
                    printf("%s\n",ui_paint(Tone::Dim,std::string("  ")+tr("输入 /go 批准并开始执行，或直接回复修改意见；Shift+Tab 或 /plan 退出计划模式。")).c_str());
                }
                a->plan_submitted=true;
                a->state="本轮结束";
                rc=0;
                goto done;
            }
            if((denied&&!steered)||app_cancelled(a)){
                pending(a,calls,i+1);
                if(denied)a->state="已取消";
                seterr(a,denied?tr("操作已取消。"):tr("任务已停止。"));
                goto done;
            }
            if(steered){
                // The rest of this batch was planned before the user's
                // reason; let the model look at it first.
                pending(a,calls,i+1);
                break;
            }
        }
    }
    done:
    progress_clear(a);
    const bool cancelled=app_cancelled(a);
    if(!a->error[0]&&rc)seterr(a,cancelled?tr("任务已停止。"):tr("达到步骤上限，任务未确认完成。"));
    if(cancelled)a->state="已取消";
    else if(rc&&strcmp(a->state,"已取消"))a->state="失败";
    if(rc&&!cancelled&&a->approval_unavailable)
        seterr(a,tr("需要批准，但当前没有可交互的终端；请使用 --approval edit 或 --approval full 重新运行。"));
    if(!a->quiet_human)print_turn_footer(*a,task_started,rc,cancelled);
    history_checkpoint(*a,history_start+1);
    if(a->record)save_record(a);
    return rc;
}
void save_record(App *a){
    char base[PATH_MAX],directory[PATH_MAX],path[PATH_MAX],id[33],leaf[48];
    std::string state_path=state_base();
    if(state_path.size()>=sizeof base)return;
    snprintf(base,sizeof base,"%s",state_path.c_str());
    if(path_suffix(directory,base,"/desk-agent/sessions"))return;
    id_string(id);
    snprintf(leaf,sizeof leaf,"/%s.json",id);
    if(path_suffix(path,directory,leaf))return;
    J *record=obj();
    put(record,"version",str(VERSION));
    put(record,"state",str(a->state));
    put(record,"messages",copy(a->messages));
    const char *data=json_object_to_json_string_ext(record,JSON_C_TO_STRING_PRETTY);
    if(!mkdirs(directory,0700)&&!atomic_file(path,data,strlen(data),0600))printf(tr("会话记录：%s（分享前检查隐私内容）\n"),path);
    else fputs(tr("无法保存会话记录。\n"),stderr);
    json_object_put(record);
}
