#include "edit/tool_scope.h"

namespace whiteout::flakes::edit {

void FollowScope(ToolScope& scope, const EditSession& session) {
    FollowList(scope.followClips, session, HandleKind::Clip, scope.picked);
    FollowList(scope.followNodes, session, HandleKind::Node, scope.nodes);
}

} // namespace whiteout::flakes::edit
