#include "UI/SavedLayouts.hpp"

#include <cassert>
#include <limits>

int main()
{
    using namespace IWXMVM::UI;
    using nlohmann::json;
    const auto legacy = json{{"panel", 26.0}, {"timeline", 14.0}, {"timelineWithGraph", 25.0}};
    auto prefs = legacy;
    assert(SavedLayouts::Read(legacy).empty());
    const SavedLayouts::Collection expected{{"Overview", {30, 12, 20}}, {"Scène 2", {35, 18, 31}}};
    prefs["saved"] = SavedLayouts::Write(expected);
    assert(SavedLayouts::Read(json::parse(prefs.dump())) == expected);
    assert(prefs.at("panel") == legacy.at("panel"));

    auto edited = prefs;
    edited["saved"]["missing value"] = {{"panel", 30}, {"timeline", 12}};
    edited["saved"]["bad type"] = {{"panel", "30"}, {"timeline", 12}, {"timelineWithGraph", 20}};
    edited["saved"]["negative"] = {{"panel", 30}, {"timeline", -8}, {"timelineWithGraph", 20}};
    edited["saved"]["overflow"] = {{"panel", 1e100}, {"timeline", 12}, {"timelineWithGraph", 20}};
    edited["saved"]["broken entry"] = 42;
    edited["saved"]["##hidden"] = legacy;
    edited["saved"][" "] = legacy;
    assert(SavedLayouts::Read(edited) == expected);
    prefs["saved"] = json::array();
    assert(SavedLayouts::Read(prefs).empty());

    auto many = json::object();
    for (std::size_t i = 0; i < SavedLayouts::MAX_LAYOUTS + 5; ++i)
        many[std::to_string(i)] = legacy;
    assert(SavedLayouts::Read(json{{"saved", many}}).size() == SavedLayouts::MAX_LAYOUTS);
    assert(!SavedLayouts::NameError("Scène 2"));
    assert(!SavedLayouts::NameError(std::string(SavedLayouts::MAX_NAME_BYTES, 'x')));
    assert(SavedLayouts::NameError(std::string(SavedLayouts::MAX_NAME_BYTES + 1, 'x')));
    assert(SavedLayouts::NameError("Leading tab\t"));
    assert(SavedLayouts::NameError(" Trailing"));
    assert(SavedLayouts::NameError("Trailing "));
    assert(SavedLayouts::NameError("Name##id"));
    assert(SavedLayouts::NameError(std::string_view("a\0b", 3)));
    assert(!SavedLayouts::ValidSizes({30, std::numeric_limits<float>::infinity(), 36}));
    assert(!SavedLayouts::ValidSizes({30, 12, std::numeric_limits<float>::quiet_NaN()}));
}
