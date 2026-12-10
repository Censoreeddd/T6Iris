#include "StdInclude.hpp"
#include "Test.hpp"

#include "UI/ReadoutMath.hpp"

using namespace IWXMVM::UI;

// The numbers behind the readouts a look draws over the view (UI/ReadoutMath.hpp)

TEST("the game's yaw 0 is east, 90 north, 180 west and -90 south, as headings clockwise from north")
{
    CHECK_NEAR(ReadoutMath::HeadingFromYaw(0.0f), 90.0f, 1e-4f);
    CHECK_NEAR(ReadoutMath::HeadingFromYaw(90.0f), 0.0f, 1e-4f);
    CHECK_NEAR(ReadoutMath::HeadingFromYaw(180.0f), 270.0f, 1e-4f);
    CHECK_NEAR(ReadoutMath::HeadingFromYaw(-90.0f), 180.0f, 1e-4f);
    // (turning left, which grows the yaw, turns the heading toward north and on to west)
    CHECK_NEAR(ReadoutMath::HeadingFromYaw(45.0f), 45.0f, 1e-4f);
    CHECK_NEAR(ReadoutMath::HeadingFromYaw(135.0f), 315.0f, 1e-4f);
}

TEST("a heading is from 0 up to, never at, 360 whatever the yaw has turned to")
{
    for (float yaw = -1000.0f; yaw <= 1000.0f; yaw += 7.3f)
    {
        const auto heading = ReadoutMath::HeadingFromYaw(yaw);
        CHECK(heading >= 0.0f);
        CHECK(heading < 360.0f);
    }
    CHECK_NEAR(ReadoutMath::HeadingFromYaw(450.0f), 0.0f, 1e-3f);
    CHECK_NEAR(ReadoutMath::HeadingFromYaw(-270.0f), 0.0f, 1e-3f);
    // (a yaw that is not a number is north)
    CHECK_NEAR(ReadoutMath::HeadingFromYaw(std::nanf("")), 0.0f, 0.0f);
    CHECK_NEAR(ReadoutMath::HeadingFromYaw(INFINITY), 0.0f, 0.0f);
}

TEST("the compass has eight points, each 45 degrees wide about its own heading")
{
    CHECK(ReadoutMath::Cardinal(0.0f) == "N");
    CHECK(ReadoutMath::Cardinal(45.0f) == "NE");
    CHECK(ReadoutMath::Cardinal(90.0f) == "E");
    CHECK(ReadoutMath::Cardinal(135.0f) == "SE");
    CHECK(ReadoutMath::Cardinal(180.0f) == "S");
    CHECK(ReadoutMath::Cardinal(225.0f) == "SW");
    CHECK(ReadoutMath::Cardinal(270.0f) == "W");
    CHECK(ReadoutMath::Cardinal(315.0f) == "NW");
    // the edges: 22.5 is where north gives way to north-east
    CHECK(ReadoutMath::Cardinal(22.4f) == "N");
    CHECK(ReadoutMath::Cardinal(22.5f) == "NE");
    CHECK(ReadoutMath::Cardinal(337.4f) == "NW");
    CHECK(ReadoutMath::Cardinal(337.5f) == "N");
    CHECK(ReadoutMath::Cardinal(359.9f) == "N");
}

TEST("a heading past a full turn, or before one, is the same point, and one that is not a number is north")
{
    CHECK(ReadoutMath::Cardinal(360.0f) == "N");
    CHECK(ReadoutMath::Cardinal(450.0f) == "E");
    CHECK(ReadoutMath::Cardinal(-90.0f) == "W");
    CHECK(ReadoutMath::Cardinal(-720.0f + 180.0f) == "S");
    CHECK(ReadoutMath::Cardinal(std::nanf("")) == "N");
    CHECK(ReadoutMath::Cardinal(-INFINITY) == "N");
}

TEST("every yaw the camera can have gives a point of the compass")
{
    for (float yaw = -720.0f; yaw <= 720.0f; yaw += 0.7f)
    {
        const auto point = ReadoutMath::Cardinal(ReadoutMath::HeadingFromYaw(yaw));
        CHECK(point == "N" || point == "NE" || point == "E" || point == "SE" || point == "S" || point == "SW" ||
              point == "W" || point == "NW");
    }
}

TEST("a clock reads minutes and seconds, with hours only when there are some")
{
    CHECK(ReadoutMath::FormatClock(0.0) == "0:00");
    CHECK(ReadoutMath::FormatClock(7.0) == "0:07");
    CHECK(ReadoutMath::FormatClock(59.99) == "0:59");
    CHECK(ReadoutMath::FormatClock(60.0) == "1:00");
    CHECK(ReadoutMath::FormatClock(125.0) == "2:05");
    CHECK(ReadoutMath::FormatClock(723.0) == "12:03");
    CHECK(ReadoutMath::FormatClock(3599.0) == "59:59");
    CHECK(ReadoutMath::FormatClock(3600.0) == "1:00:00");
    CHECK(ReadoutMath::FormatClock(3723.0) == "1:02:03");
}

TEST("a clock never goes before 0 and a number that is not one reads 0")
{
    CHECK(ReadoutMath::FormatClock(-5.0) == "0:00");
    CHECK(ReadoutMath::FormatClock(std::nan("")) == "0:00");
    CHECK(ReadoutMath::FormatClock(-INFINITY) == "0:00");
    // (and a huge one doesn't overflow)
    CHECK(!ReadoutMath::FormatClock(1.0e300).empty());
    CHECK(!ReadoutMath::FormatClock(INFINITY).empty());
}
