#include <cornflakes/core/determinism.hpp>
#include <cornflakes/interface/diagnostics/issue.hpp>

#include <algorithm>
#include <utility>

namespace whiteout::cornflakes {

void IssueBag::push(Issue issue) {
    if (issue.severity >= Severity::Error) {
        ++m_errorCount;
    }
    if (issue.severity == Severity::Fatal) {
        ++m_fatalCount;
    }
    m_issues.push_back(issue);
}

bool IssueBag::knows(const Issue& issue) const noexcept {
    return std::any_of(m_issues.begin(), m_issues.end(), [&](const Issue& i) {
        return i.category == issue.category && i.code == issue.code && i.message == issue.message;
    });
}

void IssueBag::pushOnce(const Issue& issue) {
    if (!knows(issue)) {
        push(issue);
    }
}

void IssueBag::takeNew(const IssueBag& other) {
    for (const Issue& issue : other.m_issues) {
        if (knows(issue)) {
            continue;
        }
        push(issue);
        const auto text =
            std::find_if(other.m_kept.begin(), other.m_kept.end(), [&](const auto& kept) {
                return kept->data() == issue.message.data();
            });
        if (text != other.m_kept.end()) {
            m_kept.push_back(*text);
        }
    }
}

std::string_view IssueBag::keep(std::string message) {
    const auto same = std::find_if(m_kept.begin(), m_kept.end(),
                                   [&](const auto& kept) { return *kept == message; });
    if (same != m_kept.end()) {
        return **same;
    }
    return *m_kept.emplace_back(std::make_shared<const std::string>(std::move(message)));
}

bool IssueBag::hasErrors() const noexcept {
    return m_errorCount > 0;
}

bool IssueBag::hasFatal() const noexcept {
    return m_fatalCount > 0;
}

std::span<const Issue> IssueBag::view() const noexcept {
    return {m_issues.data(), m_issues.size()};
}

std::size_t IssueBag::size() const noexcept {
    return m_issues.size();
}

void IssueBag::clear() noexcept {
    m_issues.clear();
    m_kept.clear();
    m_errorCount = 0;
    m_fatalCount = 0;
}

}
