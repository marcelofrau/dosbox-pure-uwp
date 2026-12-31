#include "../Content/ProbeHelpers.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifdef NDEBUG
#error This test requires assertions to be enabled.
#endif

int main()
{
    using namespace dosbox_uwp::probe_detail;

    // Round2
    assert(Round2(1.234) == 1.23);
    assert(Round2(1.236) == 1.24);
    assert(Round2(0.0) == 0.0);

    // ComputeStats empty
    {
        auto s = ComputeStats({});
        assert(s["count"] == 0 && s["avg"] == 0.0 && s["max"] == 0.0);
    }
    // ComputeStats sorted/unsorted distribution
    {
        std::vector<float> vals;
        for (int i = 100; i >= 1; --i) vals.push_back((float)i);
        auto s = ComputeStats(vals);
        assert(s["count"] == 100);
        assert(s["min"] == 1.0);
        assert(s["max"] == 100.0);
        assert(std::fabs(s["avg"].get<double>() - 50.5) < 0.02);
        assert(s["p50"].get<double>() >= 49.0 && s["p50"].get<double>() <= 51.0);
        assert(s["p95"].get<double>() >= 94.0 && s["p95"].get<double>() <= 96.0);
        assert(s["p99"].get<double>() >= 98.0 && s["p99"].get<double>() <= 100.0);
    }

    // UrlDecode
    assert(UrlDecode("hello+world%21") == "hello world!");
    assert(UrlDecode("E%3A%5CGames%5CDoom%202.zip") == "E:\\Games\\Doom 2.zip");
    assert(UrlDecode("bad%ZZ%2") == "bad%ZZ%2");
    assert(UrlDecode("") == "");

    // ParseQuery
    {
        auto q = ParseQuery("limit=50&level=warn&contains=audio+skip&flag");
        assert(q.size() == 4);
        assert(q["limit"] == "50");
        assert(q["level"] == "warn");
        assert(q["contains"] == "audio skip");
        assert(q["flag"] == "");
    }
    assert(ParseQuery("").empty());

    // LevelName / ParseLevel
    assert(std::strcmp(LevelName(0), "trace") == 0);
    assert(std::strcmp(LevelName(1), "debug") == 0);
    assert(std::strcmp(LevelName(2), "info") == 0);
    assert(std::strcmp(LevelName(3), "warn") == 0);
    assert(std::strcmp(LevelName(4), "error") == 0);
    assert(std::strcmp(LevelName(5), "critical") == 0);
    assert(std::strcmp(LevelName(99), "off") == 0);

    assert(ParseLevel("trace") == 0);
    assert(ParseLevel("debug") == 1);
    assert(ParseLevel("info") == 2);
    assert(ParseLevel("warn") == 3 && ParseLevel("warning") == 3);
    assert(ParseLevel("error") == 4 && ParseLevel("err") == 4);
    assert(ParseLevel("critical") == 5);
    assert(ParseLevel("unknown") == 0);

    // ThrottleModeName
    assert(std::strcmp(ThrottleModeName(0), "NONE") == 0);
    assert(std::strcmp(ThrottleModeName(5), "VSYNC") == 0);
    assert(std::strcmp(ThrottleModeName(6), "UNBLOCKED") == 0);
    assert(std::strcmp(ThrottleModeName(-1), "UNKNOWN") == 0);
    assert(std::strcmp(ThrottleModeName(99), "UNKNOWN") == 0);

    // StatusText
    assert(std::strcmp(StatusText(200), "OK") == 0);
    assert(std::strcmp(StatusText(204), "No Content") == 0);
    assert(std::strcmp(StatusText(400), "Bad Request") == 0);
    assert(std::strcmp(StatusText(404), "Not Found") == 0);
    assert(std::strcmp(StatusText(405), "Method Not Allowed") == 0);
    assert(std::strcmp(StatusText(500), "Internal Server Error") == 0);

    std::puts("PASS: dosbox probe_helpers");
    return 0;
}
