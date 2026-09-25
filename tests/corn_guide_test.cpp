// A PopcornFX emitter's animation-visibility guide, as the Nodes form edits it:
// read as the game reads it, written as the 3ds Max exporter writes it.

#include "edit/corn_guide.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace whiteout::flakes::edit;

TEST_CASE("an empty guide shows the effect in every animation", "[corn_guide]") {
    const CornGuide guide = DecodeCornGuide("");
    CHECK(guide.alwaysOn);
    CHECK(guide.exceptions.empty());
    CHECK(CornGuideShows(guide, "Death"));
}

TEST_CASE("the exceptions are the names set opposite the default, wherever the default comes",
          "[corn_guide]") {
    const CornGuide on = DecodeCornGuide("Always=On, Stand 1=Off, Walk=On, Death=off");
    CHECK(on.alwaysOn);
    CHECK(on.exceptions == std::vector<std::string>{"Stand 1", "Death"});

    // A bare name is on; the game only searches it once the default is off.
    const CornGuide off = DecodeCornGuide(" Attack , Spell=ON ,Stand=Off, always = off ");
    CHECK_FALSE(off.alwaysOn);
    CHECK(off.exceptions == std::vector<std::string>{"Attack", "Spell"});

    CHECK(DecodeCornGuide("Always=On, Death=Off, death=Off").exceptions == std::vector<std::string>{"Death"});
}

TEST_CASE("the guide is written as the Max exporter writes it and reads back the same", "[corn_guide]") {
    CornGuide guide;
    CHECK(EncodeCornGuide(guide) == "Always=On");
    guide.exceptions = {"Stand", "Death"};
    CHECK(EncodeCornGuide(guide) == "Always=On, Stand=Off, Death=Off");
    guide.alwaysOn = false;
    const std::string written = EncodeCornGuide(guide);
    CHECK(written == "Always=Off, Stand=On, Death=On");
    const CornGuide back = DecodeCornGuide(written);
    CHECK(back.alwaysOn == guide.alwaysOn);
    CHECK(back.exceptions == guide.exceptions);
}

TEST_CASE("an exception matches every animation whose name contains it, in any case", "[corn_guide]") {
    const CornGuide guide = DecodeCornGuide("Always=On, stand=Off");
    CHECK_FALSE(CornGuideShows(guide, "Stand"));
    CHECK_FALSE(CornGuideShows(guide, "Stand Ready"));
    CHECK_FALSE(CornGuideShows(guide, "Attack - Stand"));
    CHECK(CornGuideShows(guide, "Walk"));

    const CornGuide only = DecodeCornGuide("Always=Off, Spell=On");
    CHECK(CornGuideShows(only, "Spell Channel"));
    CHECK_FALSE(CornGuideShows(only, "Stand"));
    CHECK_FALSE(CornGuideMatches("", "Stand"));
}
