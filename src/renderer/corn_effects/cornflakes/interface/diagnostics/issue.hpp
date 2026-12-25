#pragma once

#include <cornflakes/interface/core/types.hpp>

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace whiteout::cornflakes {

enum class Severity : u8 {
    Info,
    Warning,
    Error,
    Fatal,
};

enum class Category : u8 {
    Asset,
    Binding,
    Schema,
    Vm,
    Sampler,
    Sim,
    Events,
    Render,
    Scheduler,
    Service,
    Diagnostics,
    Core,
};

struct IssueContext {
    u64 effectId = 0;
    u64 emitterId = 0;
    u64 frameId = 0;
    u32 opcodeOffset = 0;
    u32 prngSeed = 0;
    f32 timeWindowStart = 0.0F;
    f32 timeWindowEnd = 0.0F;
};

struct Issue {
    Severity severity = Severity::Info;
    Category category = Category::Core;
    u32 code = 0;
    std::string_view message;
    IssueContext context;
};

class IssueBag {
public:
    IssueBag() = default;

    void push(Issue issue);

    /// The same, unless the bag has it already.
    void pushOnce(const Issue& issue);

    /// Pushes what @p other has and this bag has not.
    void takeNew(const IssueBag& other);

    /// @p message for an `Issue` to name, kept as long as the bag or a copy of it.
    std::string_view keep(std::string message);

    bool hasErrors() const noexcept;
    bool hasFatal() const noexcept;

    std::span<const Issue> view() const noexcept;
    std::size_t size() const noexcept;

    void clear() noexcept;

private:
    bool knows(const Issue& issue) const noexcept;

    std::vector<Issue> m_issues;
    std::vector<std::shared_ptr<const std::string>> m_kept;
    u32 m_errorCount = 0;
    u32 m_fatalCount = 0;
};

}
