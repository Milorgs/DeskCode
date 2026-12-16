#ifndef DESK_H
#define DESK_H
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifdef __APPLE__
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#endif
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#include <json-c/json.h>
#ifdef __clang__
#pragma clang diagnostic pop
#endif
#include <stdbool.h>
#include <stddef.h>
#include <signal.h>
#include <limits.h>
#include <sys/types.h>
#include <cstdint>
#include "platform.hpp"
#include "http.hpp"
#include <memory>
#include <atomic>
#include <string>
#include <string_view>
#include <vector>
#include <functional>
#include <optional>
#include <map>
#define VERSION "2.0.1"
// Tool arguments carry whole files for write_file (FILE_LIMIT), and JSON
// escaping can double or triple them: quotes, newlines, \uXXXX for non-ASCII.
#define TOOL_ARGUMENTS_LIMIT (2*1024*1024)
// Tool catalogs larger than this get their descriptions shortened, so dozens
// of MCP tools do not cost tens of thousands of tokens on every request.
#define TOOL_SCHEMA_BUDGET 65536
// Large enough for real source files (roughly 6000 lines); the model context
// trims older content separately, so the limit only guards memory per file.
#define FILE_LIMIT 262144
#define EDIT_FILE_LIMIT (4*1024*1024)
#define SLICED_FILE_LIMIT (16*1024*1024)
#define COMMAND_OUTPUT_LIMIT (8*1024*1024)
#define RESPONSE_LIMIT 32000000
using J = json_object;
struct JsonDeleter {
    void operator()(J *value) const noexcept { json_object_put(value); }
};
using JsonPtr = std::unique_ptr<J,JsonDeleter>;
// Tokens a provider reported, split the way providers bill them. cost is in
// the profile's own currency and only meaningful when priced is true.
struct TokenUsage {
    std::uint64_t input=0,output=0,cache_read=0;
    double cost=0;
    bool priced=false;
    static std::uint64_t sum(std::uint64_t left,std::uint64_t right){
        return right>UINT64_MAX-left?UINT64_MAX:left+right;
    }
    void add(const TokenUsage &other){
        input=sum(input,other.input);
        output=sum(output,other.output);
        cache_read=sum(cache_read,other.cache_read);
        cost+=other.cost;
        priced=priced||other.priced;
    }
    std::uint64_t total() const {return sum(sum(input,output),cache_read);}
};
struct App {
    J *store=nullptr, *config=nullptr, *messages=nullptr;
    char root[PATH_MAX]{}, config_dir[PATH_MAX]{}, error[512]{};
    bool yes=false, auto_edit=false, shell=true, desktop=false, record=false, verbose=false, progress_visible=false;
    bool progress_animated=false;
    bool conversation_worker=false, guided_approval=false;
    // Plan mode: only read-only tools plus submit_plan are offered, so the
    // model investigates and proposes before anything changes.
    bool plan_mode=false;
    // Set when the current turn ended by submitting a plan for review.
    bool plan_submitted=false;
    std::string conversation_id{};
    size_t session_revision=0;
    size_t config_revision=0;
    std::string progress_text{};
    double progress_updated=0;
    bool thinking=false;
    double thinking_started=0;
    int max_steps=0;
    std::intptr_t task_events=-1;
    const char *state="等待任务";
    void *desktop_data=nullptr;
    void *mcp_data=nullptr;
    // Receives assistant text as it streams in; empty leaves the whole reply to
    // be printed once the response completes.
    std::function<void(const std::string &)> stream_text;
    // Tokens reported by the provider during the current task, so the live
    // status line and the closing summary can show them.
    std::uint64_t task_tokens=0;
    // Share of the context budget the latest request used (0..100), -1
    // before the first request of a context.
    int context_percent=-1;
    // The same tokens split by kind for this turn and for the whole worker
    // lifetime (one conversation), with the cost when the profile is priced.
    TokenUsage turn_usage{},session_usage{};
    // The model's own checklist for multi-step work (todo_write); owned.
    J *todos=nullptr;
    // Commands left running in the background (run_shell background or Ctrl+B).
    void *shell_data=nullptr;
    // Language servers started for this workspace (lsp.cpp).
    void *lsp_data=nullptr;
    // MCP servers supplied by the front end (ACP session/new), merged with the
    // saved configuration and enabled plugins; owned.
    J *extra_mcp=nullptr;
    // Front ends that embed the agent (ACP) observe and steer a turn through
    // these; all are optional and unset in the terminal interface.
    // approval_hook answers approve(): 1 allow, 0 deny.
    std::function<int(const char *title,const char *description,int operation)> approval_hook{};
    std::function<void(const char *id,const char *name,J *args)> on_tool_start{};
    std::function<void(const char *id,const char *name,J *args,J *result)> on_tool_end{};
    // Assistant text of one model step; streamed tells whether stream_observer
    // already received it chunk by chunk.
    std::function<void(const char *text,bool streamed)> on_assistant_text{};
    // Receives streamed text alongside stream_text, which run_task owns.
    std::function<void(const std::string &)> stream_observer{};
    // Receives the model's reasoning as it streams in (Anthropic thinking,
    // reasoning_content of OpenAI-compatible providers).
    std::function<void(const std::string &)> reasoning_observer{};
    // Progress of subagents started by delegate_task, one JSON object per
    // change: agent_id, agent, status (started, running, completed, failed,
    // cancelled) and details. Background subagents call it from their own
    // threads.
    std::function<void(J *event)> subagent_observer{};
    // Set by an approval_hook that refused with a reason for the model: the
    // refusal carries it, and the turn goes on so the model can adjust.
    std::string approval_feedback{};
    // Turn id chosen by a front end that announced the request before the
    // turn started; run_task uses it once instead of making one.
    std::string next_turn_id{};
    size_t streamed_chunks=0;
    bool progress_line=false;
    CurlHandle api_http{};
    // Headless runs (stdout redirected or --json): the final reply goes to
    // reply_out (or the JSON result) and is not echoed to the human stream.
    FILE *reply_out=nullptr;
    bool json_output=false;
    bool quiet_human=false;
    std::atomic<bool> *cancel_requested=nullptr;
    std::vector<std::pair<std::string,std::string>> extra_env{};
    // When non-null, run_task appends one {name,target,ok} entry per tool call.
    J *trace=nullptr;
    // Set when an approval was needed but no interactive terminal could answer.
    bool approval_unavailable=false;
    // True inside subagents so recursive delegation and desktop tools stay off.
    bool subagent=false;
    bool subagent_writable=false;
    std::vector<std::string> subagent_tools{};
    void *subagents_data=nullptr;
    bool sandbox=true;
    bool sandbox_no_net=false;
    bool notify=false;
    // Bytes of request per prompt token the provider actually billed, learned
    // from usage reports for context_model; 0 until a large enough request.
    double context_bytes_per_token=0;
    std::string context_model{};
    bool workspace_hooks_approved=false;
    std::string turn_id{};
    std::vector<std::string> allowed_commands{};
};
extern std::atomic<int> interrupted;
extern std::atomic<bool> input_closed;
inline bool app_cancelled(const App &app) noexcept {
    return interrupted.load(std::memory_order_relaxed)!=0||
           (app.cancel_requested&&app.cancel_requested->load(std::memory_order_relaxed));
}
inline bool app_cancelled(const App *app) noexcept {
    return app?app_cancelled(*app):(interrupted.load(std::memory_order_relaxed)!=0);
}
inline void hex_encode_lower(const unsigned char *bytes,size_t len,char *out) noexcept {
    static constexpr char hex[]="0123456789abcdef";
    for(size_t i=0;i<len;i++){
        out[i*2]=hex[bytes[i]>>4];
        out[i*2+1]=hex[bytes[i]&0x0f];
    }
    out[len*2]='\0';
}
std::string sanitize_utf8(std::string_view data);
std::string clean_secret_input(std::string_view raw);
std::string latest_command_line(std::string_view chunk);
void progress(App *app,const char *text);
void check_exit(const App &app);
void progress_clear(App *app);
void progress_tick(App *app);
std::string elapsed_label(double seconds);
std::string token_label(std::uint64_t tokens);
// format_arg lets the compiler check printf(tr("...%s"),x) arguments against
// the source string; translations keep the same conversions (tests check).
#if defined(__GNUC__)
const char *tr(const char *text) __attribute__((format_arg(1)));
#else
const char *tr(const char *text);
#endif
const char *language_code();
bool set_language(const char *code);
bool language_init(int argc,char **argv);
bool save_language(App &app,const char *code);
J *obj(void);
J *arr(void);
J *str(const char *s);
J *copy(J *j);
J *get(J *j,const char *key);
const char *sget(J *j,const char *key);
size_t alen(J *j);
J *at(J *j,size_t index);
int iget(J *j,const char *key,int fallback);
bool bget(J *j,const char *key);
bool tool_failed(J *result);
inline std::uint64_t add_tokens(std::uint64_t total,std::uint64_t amount){
    return amount>UINT64_MAX-total?UINT64_MAX:total+amount;
}
J *load_tokens(const App &app);
std::uint64_t model_tokens(J *usage,J *config);
bool record_tokens(App &app,J *config,std::uint64_t amount);
int reorder_models(App *app,const std::vector<std::string> &order);
bool valid_utf8(std::string_view text) noexcept;
std::string display_utf8(std::string_view text,size_t &used,bool final=false);
void put(J *j,const char *key,J *value);
void add(J *j,J *value);
J *err(const char *message);
void seterr(App *a,const char *message);
char *read_bytes(const char *path,size_t limit,size_t *length);
int path_suffix(char out[PATH_MAX],const char *base,const char *suffix);
int mkdirs(const char *path,unsigned int mode);
int atomic_file(const char *path,const void *data,size_t len,unsigned int mode);
// inline_row lays the choices out on one line (left/right to move) so a prompt
// can sit in a single input row, such as the approval answer under its panel.
std::optional<int> terminal_choice(const std::vector<std::string> &items,int initial,int top,
                                   const std::function<void()> &idle={},bool transient=false,bool inline_row=false,
                                   bool allow_escape=false,const std::function<void()> &on_resize={});
std::vector<std::string> approval_choices(bool preview,bool allow_session_rule=false);
char *input(const char *prompt,const char *fallback,bool secret);
// One key on a page that only moves on, back or away; idle runs meanwhile.
enum class PageKey {Next,Back,Close,End,Resized};
PageKey terminal_page_key(const std::function<void()> &idle);
void terminal_message(const std::string &text);
void terminal_activity(const std::string &text);
struct PastedChunk {
    std::string marker;
    std::string content;
};
struct ChatDraft {
    std::string text;
    int cursor=0;
    bool paused=false;
    bool complete_file=false;
    bool paste_image=false;
    bool newline_inserted=false;
    int next_paste=1;
    std::vector<PastedChunk> pastes;
    std::function<bool()> approval_pending;
    // Earlier requests of this conversation, oldest first. Ctrl+P/Ctrl+N and
    // Alt+Up/Alt+Down recall them; Up/Down keep scrolling the transcript.
    const std::vector<std::string> *history=nullptr;
};
char *editable_input(const char *prompt,const char *fallback,bool secret,const std::function<void()> &idle,ChatDraft *draft=nullptr);
// first_row is where the transcript starts filling; 0 disables the composer.
// keep_transcript records messages while the composer is off (a window too
// small for it) so they reappear once the frame returns.
void set_composer_layout(int input_row,int transcript_row,int first_row=1,bool keep_transcript=false);
void reset_transcript();
void scroll_transcript(int rows);
void scroll_transcript_page(int direction);
bool scroll_transcript_mouse(int row,int col,int button=0,bool release=false);
void scroll_transcript_bottom();
bool transcript_scrollable();
size_t transcript_hidden_lines();
void expand_draft_input(std::string &text,ChatDraft &draft);
bool find_at_mention(std::string_view text,size_t cursor,size_t &at_pos,std::string &query);
std::vector<std::string> workspace_complete_files(const App &app,std::string_view query,size_t limit=10);
std::string capture_clipboard_image(App &app);
// Save image bytes to the workspace image cache; returns the @clipboard:
// token that attaches it to a request, or empty with app.error set.
std::string stage_image(App &app,std::string_view bytes);
std::string base64_decode(std::string_view encoded);
J *prepare_user_message(App *app,const char *task);
std::string user_message_text(J *message);
std::string load_project_guide(const App &app);
J *tool_code_outline(App *app,J *args);
J *tool_delegate_research(App *app,J *args);
void record_file_change(App *app,const char *rel_path,const char *backup_path,bool existed_before,unsigned int mode_before);
bool undo_last_turn(App &app,std::string &summary);
// The workspace's checkpoint journal ({turns:[{id,files:[{path,existed,
// mode,backup}]}]}, backups in .desk-agent/backups), or null.
J *undo_journal(const char *root);
// git with an explicit argv in cwd; combined output, at most 256 KB.
int git_command(const std::string &cwd,const std::vector<std::string> &args,std::string &output);
// "/parallel fix the login | add tests @deepseek": the parts are done at the
// same time, each by its own subagent in its own git worktree (a part may
// name the model configuration that does it), and what they changed comes
// back to the workspace as uncommitted edits that /undo and /rewind know.
struct ParallelTask {std::string prompt,profile;};
constexpr size_t PARALLEL_LIMIT=6;
bool parallel_request(std::string_view text);
std::vector<ParallelTask> parse_parallel(const App &app,std::string text);
int run_parallel(App &app,const char *request);
// The closing line of a turn: how long it worked, tokens used, outcome.
void print_turn_footer(const App &app,double started,int rc,bool cancelled);
void prune_workspace_cache(const App &app);
bool glob_match(std::string_view pattern,std::string_view text,bool case_insensitive=false);
struct GitIgnore {
    std::vector<std::string> rules;
    void load(const char *root);
    bool ignored(std::string_view rel_path,bool is_dir) const;
};
bool safe_readonly_command(std::string_view command);
// The same check, also refusing git commands whose repository config at or
// above root would run programs.
bool safe_readonly_command(std::string_view command,const char *root);
bool git_config_runs_programs(const char *root);
std::string required_literal(std::string_view pattern);
bool command_allowed_in_session(const App &app,std::string_view command);
void remember_allowed_command(App &app,std::string_view command);
J *tool_web_fetch(App *app,J *args);
J *tool_web_search(App *app,J *args);
bool validate_fetch_url(const char *raw_url,std::string &clean_url,std::string &resolve_entry,std::string &err_out,bool allow_local);
J *tool_desktop_screenshot(App *app,J *args);
bool compact_conversation(App &app,std::string &summary);
bool summarize_context(App &app,J *messages,size_t end,std::string &summary);
bool sandbox_supported(void);
bool sandbox_net_supported(void);
const char *sandbox_backend(void);
bool run_pre_shell_hook(App &app,const char *command,std::string &blocked_reason);
void run_post_edit_hook(App &app,const char *rel_path,J *result);
struct CustomCommand {
    std::string name,scope,summary;
};
std::vector<CustomCommand> list_custom_commands(const App &app);
bool expand_custom_command(const App &app,std::string_view input,std::string &expanded,std::string &label);
enum class Operation { Other, FileEdit, Shell };
bool approval_required(const App &app,Operation operation=Operation::Other);
const char *permission_name(const App &app);
const char *reasoning_name(const char *effort);
int approve(App *a,const char *description,Operation operation=Operation::Other,const char *title=nullptr);
// Saved conversations of a workspace (app.root unless given), newest first.
J *history_list(const App &app,const char *workspace=nullptr);
// Saved conversations of every workspace whose text contains query (letter
// case aside), newest first: {id,title,workspace,updated,snippet}.
J *history_search(const App &app,std::string_view query,size_t limit);
// Metadata of one saved conversation (with "id"), or null.
J *history_meta(const App &app,const std::string &id);
// Workspaces that have saved conversations: workspace, conversations,
// updated, exists; newest first.
J *history_workspaces(const App &app);
bool history_valid_id(std::string_view id);
// Exclusive use of one saved conversation by one process (a desk serve
// session or a terminal conversation worker), so two front ends never
// continue and save the same conversation at once.
class ConversationLock {
    std::intptr_t handle=-1;
public:
    ConversationLock()=default;
    ~ConversationLock(){release();}
    ConversationLock(const ConversationLock &)=delete;
    ConversationLock &operator=(const ConversationLock &)=delete;
    // owner names the front end ("serve" or "terminal"; null only probes);
    // controller is the terminal process that started a worker, 0
    // otherwise. Waits up to wait_seconds for another holder to let go.
    bool acquire(const App &app,const std::string &id,const char *owner,long long controller=0,double wait_seconds=0);
    void release();
    bool held() const {return handle>=0;}
};
// Who else is using a conversation: "serve", "terminal", "unknown", or
// empty when it is free or held by a worker of this process (controller).
std::string conversation_user(const App &app,const std::string &id,long long controller=0);
// Message for a conversation that conversation_user reports in use.
const char *conversation_busy_text(const std::string &user);
long long current_process_id();
// A conversation title from a request (automatic: the first sentence, minus
// "please help me" and the like) or as typed, at most 48 characters.
std::string conversation_title(std::string_view source,bool automatic);
J *history_read(const App &app,const std::string &id);
J *history_context(const App &app,const std::string &id);
bool history_save(const App &app,const std::string &id,const std::string &title,J *config,bool deleted=false,const char *approval_mode=nullptr);
void history_checkpoint(App &app,size_t first);
void id_string(char out[33]);
double monotime(void);
// Switching models keeps the conversation: context_for_model is a copy of
// messages without what only the old model can read (signed thinking) and
// with tool call ids every provider accepts; carry_context applies it.
J *context_for_model(J *messages);
void carry_context(App &app);

// Members: other AIs a conversation invites in (src/members.cpp). Each has
// its own model configuration and a permission: chat (no tools), read
// (read-only tools) or write (the main AI's tools, approvals as the session).
// join is the "join the discussion" switch: speak every round; a member also
// speaks whenever it is @mentioned.
struct MemberDef {
    std::string id,name,persona,profile,permission="read";
    bool join=true;
    // review: speaks only after turns that changed files, and ends in a
    // verdict. autofix: DeskCode goes on by itself when it asks for changes.
    bool review=false,autofix=false;
};
struct Mentions {
    bool main=false;                  // @DeskCode
    std::vector<std::string> members; // member ids, in the order first named
};
// Where one speaker's words and tools go when several speak at once; without
// these the session's own hooks are used.
struct MemberHooks {
    std::function<void(const std::string &)> text,thought;
    std::function<void(const char *,const char *,J *)> tool_start;
    std::function<void(const char *,const char *,J *,J *)> tool_end;
};
// The id DeskCode itself has among those who discuss.
constexpr const char *MAIN_SEAT="main";
struct MemberTurn {
    MemberDef member;
    J *config=nullptr;                // the member's model configuration (borrowed)
    std::vector<MemberDef> roster;
    std::string diff,reason;
    bool review=false;                // judge the diff and give a verdict
    bool discuss=false;               // a seat in a discussion: reads, never writes
    const MemberHooks *hooks=nullptr;
};
struct MemberReply {
    bool ok=false,cancelled=false;
    std::string text,tools,error;
    std::string verdict;              // of a review: "pass", "changes" or ""
    TokenUsage usage{};
};
// How many bytes of messages and tools one request may carry for app's model.
size_t request_byte_limit(const App &app);
bool member_name_valid(std::string_view name);
bool member_permission_valid(std::string_view permission);
J *member_json(const MemberDef &member);
bool member_from_json(J *value,MemberDef &out);
Mentions parse_mentions(std::string_view text,const std::vector<MemberDef> &members);
// The conversation as members read it, every author named, within budget bytes.
std::string member_transcript(J *messages,size_t budget);
// The verdict a review opens with: "pass", "changes", or "" when it has none.
std::string review_verdict(std::string_view text);
// What a member said, from the note that carries it in the main context.
std::string member_note_text(J *message);
// A member's reply as the main AI sees it: a user message that names its author.
J *member_note(const MemberDef &member,const MemberReply &reply);
// One member's turn: its own App, the session's hooks for streaming, tool
// cards and approvals, and the session's turn id for its file changes.
MemberReply run_member_turn(App &session,const MemberTurn &turn,std::atomic<bool> *cancel);
// The same turn in two steps, so several can run at once: building it reads
// the session and belongs on the session's thread, run() touches only the
// member's own App and may run on any thread. turn and its config must
// outlive it.
class MemberRun {
public:
    MemberRun(App &session,const MemberTurn &turn,std::atomic<bool> *cancel);
    ~MemberRun();
    MemberRun(const MemberRun &)=delete;
    MemberRun &operator=(const MemberRun &)=delete;
    MemberReply run();
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
// What someone said in a discussion, for the main AI's context and history.
J *discussion_note(const MemberDef &member,const MemberReply &reply,int round);
bool history_save_members(const App &app,const std::string &id,J *members);
int store_load(App *a);
bool valid_reasoning_effort(J *config,J *value);
int normalize_base_url(App *a,J *config);
int config_valid(App *a,J *config);
J *config_default(const char *name);
int save_config(App *a,J *config,bool clear_session=true);
bool same_model(J *left,J *right);
int activate(App *a,const char *name);
int config_name_valid(const char *name);
struct ProviderPreset {const char *label,*slug,*protocol,*base_url,*model,*key;};
const std::vector<ProviderPreset> &provider_presets();
// The slug, or the protocol for the two generic entries.
const char *preset_id(const ProviderPreset &preset);
bool same_endpoint(const char *left,const char *right);
std::string public_base_url(const char *url);
// A change to a saved model configuration from a desk serve client. Fields
// left at their defaults keep what is saved; api_key empty keeps the saved
// key unless the configuration moves to another server.
struct ProfileEdit {
    std::string original,name,preset,protocol,base_url,model,api_key,reasoning_effort;
    bool has_key=false,has_effort=false,make_active=false;
    long long context_window=-1,reported_context_window=-1;
};
// Returns the saved entry (its key included: never send it to a client), or
// null with a->error set; status is the HTTP status to answer either way.
J *store_save_profile(App *a,const ProfileEdit &edit,int &status);
int store_delete_profile(App *a,const char *name,int &status);
int store_set_active(App *a,const char *name,int &status);
int api_check(App *a,J *config);
J *api_models(App *a,J *config);
int model_context_window(J *config);
// Request size as the context budget counts it (images at a flat rate).
size_t context_request_bytes(J *messages,J *tools);
// Learn the byte-to-token ratio of the current model from a usage report.
void observe_prompt_tokens(App &app,size_t request_bytes,std::uint64_t prompt_tokens);
J *parse_tool_arguments(const char *text);
J *api_complete(App *a,J *config,J *messages,J *tools);
// Filled with streamed assistant text as it arrives; empty means wait for the
// complete response.
J *native_payload(J *config,J *messages,J *tools,bool prompt_cache=false);
J *native_response(App *a,J *data);
J *api_request(App *a,J *config,const char *endpoint,J *payload,void *stream=nullptr);
J *schemas(App *a);
J *tool_call(App *a,const char *name,J *arguments);
J *run_command(App *a,const char *command,int timeout_ms);
bool file_matches_digest(App *a,const std::string &target,const std::string &digest);
// True for environment entries that may carry credentials and are withheld
// from commands, language servers and other child processes.
bool sensitive_env(std::string_view key,std::string_view value);
// The result of a tool whose approval was refused, or could not be asked for.
J *denied_result(App *a,const char *refusal);
// A JSON number printed the short way (2.9, not 2.8999999999999999).
J *json_number(double value);
int resolve_file(App *a,const char *path,char out[PATH_MAX]);
char *sha256(const void *bytes,size_t len);
J *desktop_snapshot(App *a,const char *app,const char *filter=nullptr);
J *desktop_act(App *a,const char *ref,const char *action,const char *text);
void desktop_clear(App *a);
void desktop_destroy(App *a);
bool desktop_compiled(void);
void reset_session(App *a);
int run_task(App *a,const char *task);
J *context(App *a,J *tools,bool *compacted=nullptr,size_t *used_bytes=nullptr);
void save_record(App *a);
void app_cleanup(App *a);
// Token accounting and optional per-profile prices (price_input,
// price_output, price_cache_read per million tokens; price_currency).
TokenUsage usage_from_response(J *usage,bool native,J *config);
bool usage_priced(J *config);
std::string usage_cost_label(J *config,double cost);
// The model's checklist for multi-step work.
J *tool_todo_write(App *app,J *args);
std::string todo_progress(J *todos);
std::string todo_render(J *todos,bool color);
// Plan mode: tools that cannot change anything outside the conversation.
bool plan_safe_tool(const char *name);
// Checkpoints: restore the files changed by the given turns, newest first.
bool undo_turns(App &app,const std::vector<std::string> &turn_ids,std::string &summary);
// Drop the transcript and context from the user message of turn_id onward.
bool history_rewind(App &app,const std::string &turn_id);
// Background commands started by run_shell(background) or Ctrl+B.
extern std::atomic<bool> background_requested;
J *start_background_command(App *a,const char *command);
J *tool_shell_output(App *a,J *args);
J *tool_shell_kill(App *a,J *args);
size_t background_shell_count(App *a);
void shells_destroy(App *a);
// Language servers (lsp.cpp): diagnostics after edits and code navigation.
bool lsp_available(const App &app);
void lsp_attach_diagnostics(App &app,const char *full_path,J *result);
J *tool_lsp(App *a,J *args);
void lsp_destroy(App *a);
// Skills and plugins (plugins.cpp).
struct SkillInfo {std::string name,description,directory,scope;};
std::vector<SkillInfo> list_skills(const App &app);
// "/skills" text; skills named like a built-in command are flagged, since
// the built-in always wins when the name is typed.
std::string skills_listing(const App &app);
bool reserved_slash_command(std::string_view name);
J *skill_tool_definition(const App &app);
J *tool_skill(App *a,J *args);
bool expand_skill_command(const App &app,std::string_view input,std::string &expanded,std::string &label);
struct PluginInfo {std::string name,version,description,directory,source;bool enabled=true;};
std::vector<PluginInfo> list_plugins(const App &app);
// Roots of enabled plugins, for their commands, skills, hooks and MCP servers.
std::vector<PluginInfo> enabled_plugins(const App &app);
J *plugin_mcp_servers(const App &app);
int plugin_cli(App &app,int argc,char **argv,int first);
// Markdown front matter (--- key: value ---) used by skills and commands.
bool parse_frontmatter(std::string_view text,std::map<std::string,std::string> &fields,std::string_view &body);
// Agent Client Protocol server on stdin/stdout (acp.cpp).
int acp_main(App &app);
// Custom & parallel writable subagents with git worktree isolation (agents.cpp).
struct SubagentInfo {
    std::string name,description,instructions,scope,file,model;
    std::vector<std::string> tools;
    bool readonly=false,worktree=false;
    int max_steps=16;
};
std::vector<SubagentInfo> list_subagents(const App &app);
std::string delegate_task_description(const App &app);
J *tool_delegate_task(App *app,J *args);
J *tool_subagent_output(App *app,J *args);
void subagents_destroy(App *app);
// Daemon server (`desk serve`), attach client (`desk attach`), and native OS notifications (serve.cpp).
void notify_user_event(const App &app,const char *title,const char *body);
int serve_main(App &app,int argc,char **argv,int first);
int attach_main(App &app,int argc,char **argv,int first);
#endif
