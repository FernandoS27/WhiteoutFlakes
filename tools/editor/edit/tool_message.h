#pragma once

// ============================================================================
// What a Workshop tool last said: the outcome of its main button, or why there
// was none. It is about the model as the tool left it, so it goes when the
// model moves on: another edit, or an undo.
// ============================================================================

#include "whiteout/flakes/types.h"

#include <string>
#include <string_view>
#include <utility>

namespace whiteout::flakes::edit {

class ToolMessage {
public:
    enum class Kind : u8 {
        Done,    ///< It was done, and what came of it.
        Note,    ///< Nothing was asked of the model.
        Refused, ///< It was not done, and why.
    };

    void Done(std::string words) {
        Say(Kind::Done, std::move(words));
    }
    void Note(std::string words) {
        Say(Kind::Note, std::move(words));
    }
    void Refuse(std::string words) {
        Say(Kind::Refused, std::move(words));
    }
    /// Another sentence after what is said, or @p words alone, as a note.
    void Add(std::string_view words) {
        if (text_.empty()) {
            Note(std::string(words));
            return;
        }
        text_ += ' ';
        text_ += words;
    }
    void Clear() {
        text_.clear();
    }

    bool empty() const {
        return text_.empty();
    }
    const std::string& text() const {
        return text_;
    }
    Kind kind() const {
        return kind_;
    }

    /// Asked each frame it shows, with where the model stands: the first time
    /// holds the message to it, and once it stands elsewhere the message goes.
    /// The tool says it before or after its own commit, in either order.
    void Follow(u64 session, u32 revision) {
        if (text_.empty())
            return;
        if (fresh_) {
            fresh_ = false;
            session_ = session;
            revision_ = revision;
        } else if (session_ != session || revision_ != revision) {
            text_.clear();
        }
    }

private:
    void Say(Kind kind, std::string words) {
        kind_ = kind;
        text_ = std::move(words);
        fresh_ = true;
    }

    std::string text_;
    Kind kind_ = Kind::Done;
    bool fresh_ = false;
    u64 session_ = 0;
    u32 revision_ = 0;
};

} // namespace whiteout::flakes::edit
