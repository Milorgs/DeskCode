// Structured session events shared by `desk acp` and `desk serve`: Agent Client
// Protocol SessionUpdate objects for tool calls, plans and messages, approval
// options, and the line diffs both front ends show.
#ifndef DESK_SESSION_EVENTS_HPP
#define DESK_SESSION_EVENTS_HPP
#include "desk.hpp"
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace session_events {
// One line of at most limit bytes, cut on a character boundary.
std::string clip(std::string text,size_t limit);
// Terminal color and cursor sequences removed (approval text is written for
// a terminal panel).
std::string strip_ansi(std::string_view text);
// ACP ToolKind: read, search, edit, execute, fetch, think or other.
const char *tool_kind(std::string_view name);
std::string tool_title(std::string_view name,J *args);
// Risk class of an operation awaiting approval: read, edit, execute,
// network, desktop or other.
const char *risk_class(std::string_view tool,int operation);

// SessionUpdate objects (owned by the caller).
J *message_chunk(std::string_view text);
J *thought_chunk(std::string_view text);
J *plan_update(J *todos);
J *mode_update(const char *mode);
// PermissionOption[] for an approval of the given Operation.
J *permission_options(int operation);

struct DiffStat {
    size_t added=0,removed=0;
};
// Line counts of the change from before to after.
DiffStat diff_stat(std::string_view before,std::string_view after);
// A unified diff (---/+++ headers, @@ hunks). Text that is not UTF-8 or holds
// NUL bytes is reported as binary. truncated is set when the output was cut
// at max_bytes.
std::string unified_diff(std::string_view before,std::string_view after,const std::string &path,
                         bool before_exists=true,bool after_exists=true,size_t context=3,
                         size_t max_bytes=524288,bool *truncated=nullptr);

// Text of a file for previews: missing files and files that cannot be shown
// (too large, binary, unreadable) are told apart from empty ones.
struct FileText {
    bool exists=false,shown=false;
    std::string text;
};
FileText read_file_text(const std::string &path,size_t limit);

// Builds tool_call and tool_call_update updates for one turn, remembering a
// file's text before an edit so the update can carry the change.
class ToolTracker {
public:
    explicit ToolTracker(App &app):app(app){}
    // tool_call update for a call that is starting.
    J *started(const char *id,const char *name,J *args);
    // Updates for a finished call, in order: a plan update after todo_write
    // or the plan text after submit_plan, then the tool_call_update.
    std::vector<JsonPtr> finished(const char *id,const char *name,J *args,J *result);
    // The call in progress, for approval requests raised inside it.
    const std::string &current_id() const {return current;}
    const std::string &current_name() const {return current_tool;}
    J *current_args() const {return current_input.get();}
    void clear();
private:
    struct Pending {
        std::string path;
        FileText before;
        double started=0;
    };
    App &app;
    std::map<std::string,Pending> pending;
    std::string current,current_tool;
    JsonPtr current_input;
};

// History messages (provider format) as display entries:
// {role:"user",text,turn_id}, {role:"assistant",text},
// {role:"tool",tool_call_id,name,title,kind,status}.
J *transcript_entries(J *messages,size_t limit=2000);
}
#endif
