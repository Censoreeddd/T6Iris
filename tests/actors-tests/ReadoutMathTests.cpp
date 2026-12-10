#include "StdInclude.hpp"
#include "Test.hpp"

#include "UI/ReadoutMath.hpp"

using namespace IWXMVM::UI;

// The numbers behind the readouts a look draws over the view (UI/ReadoutMath.hpp)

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
