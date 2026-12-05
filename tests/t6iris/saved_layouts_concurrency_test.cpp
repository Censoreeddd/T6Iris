#include "UI/SavedLayouts.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

namespace
{
    using namespace IWXMVM::UI;
    using namespace SavedLayouts;

    void check(bool ok, const char* message)
    {
        if (!ok)
        {
            std::cerr << message << '\n';
            std::exit(1);
        }
    }

    const LayoutMath::Sizes editing{34, 18, 30};
    const LayoutMath::Sizes capture{26, 10, 20};
    const LayoutMath::Sizes grading{30, 13, 22};

    void independent_edits_and_retries()
    {
        const Collection base{{"Edit", editing}};
        auto desired = base;
        desired.emplace("Color", grading);
        Collection disk{{"Edit", capture}, {"Other editor", editing}};
        const Collection merged{{"Edit", capture}, {"Color", grading}, {"Other editor", editing}};
        check(Merge(base, desired, disk) == MergeResult::Saved && disk == merged,
              "A new layout must preserve another editor's updates and additions.");
        check(Merge(base, desired, disk) == MergeResult::Saved && disk == merged,
              "Retrying an identical addition must be idempotent.");
        check(Merge(base, base, disk) == MergeResult::Saved && disk == merged,
              "An unchanged stale editor must preserve newer layouts.");
    }

    void conflicting_changes_are_atomic()
    {
        const Collection base{{"Capture", capture}, {"Edit", editing}};
        auto desired = base;
        desired.erase("Capture");
        desired["Edit"] = grading;
        Collection disk{{"Capture", capture}, {"Edit", capture}};
        const auto original = disk;
        check(Merge(base, desired, disk) == MergeResult::Conflict && disk == original,
              "A conflicting update must preserve all earlier keys, including pending deletions.");

        const Collection deletesCapture{{"Edit", editing}};
        disk = {{"Capture", grading}, {"Edit", editing}};
        const auto concurrentEdit = disk;
        check(Merge(base, deletesCapture, disk) == MergeResult::Conflict && disk == concurrentEdit,
              "A stale delete must preserve a concurrent edit.");
        disk = deletesCapture;
        check(Merge(base, deletesCapture, disk) == MergeResult::Saved && disk == deletesCapture,
              "Retrying an already committed delete must be idempotent.");
    }

    void capacity_applies_after_merge()
    {
        Collection base;
        for (std::size_t i = 0; i + 1 < MAX_LAYOUTS; ++i)
            base.emplace("Shared " + std::to_string(i), editing);
        auto desired = base;
        desired.emplace("Capture", capture);
        auto disk = base;
        disk.emplace("Color", grading);
        const auto full = disk;
        check(Merge(base, desired, disk) == MergeResult::Full && disk == full,
              "Concurrent additions cannot exceed the maximum or overwrite the newer layout.");

        desired.erase("Shared 0");
        auto expected = full;
        expected.erase("Shared 0");
        expected.emplace("Capture", capture);
        check(Merge(base, desired, disk) == MergeResult::Saved && disk == expected,
              "A replacement at capacity must succeed regardless of key order.");
    }
}

int main()
{
    independent_edits_and_retries();
    conflicting_changes_are_atomic();
    capacity_applies_after_merge();
    std::cout << "Named layout concurrent edit checks passed.\n";
}
