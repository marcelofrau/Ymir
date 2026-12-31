#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <platform/uwp/rest_probe_helpers.hpp>

using Catch::Approx;
using platform::uwp::probe::ComputeWindowSummary;
using platform::uwp::probe::QueryHasFlag;
using platform::uwp::probe::QueryParam;
using platform::uwp::probe::StatusText;

TEST_CASE("StatusText maps standard HTTP codes and unknown defaults", "[uwp][probe]") {
    CHECK(StatusText(200) == "OK");
    CHECK(StatusText(204) == "No Content");
    CHECK(StatusText(400) == "Bad Request");
    CHECK(StatusText(404) == "Not Found");
    CHECK(StatusText(405) == "Method Not Allowed");
    CHECK(StatusText(500) == "Internal Server Error");
    CHECK(StatusText(418) == "Internal Server Error");
}

TEST_CASE("QueryHasFlag recognizes bare keys and truthy values", "[uwp][probe]") {
    CHECK(QueryHasFlag("reset", "reset"));
    CHECK(QueryHasFlag("a=0&reset=1", "reset"));
    CHECK(QueryHasFlag("reset=true&foo=bar", "reset"));
    CHECK(QueryHasFlag("reset=yes", "reset"));
    CHECK_FALSE(QueryHasFlag("reset=0", "reset"));
    CHECK_FALSE(QueryHasFlag("reset=false", "reset"));
    CHECK_FALSE(QueryHasFlag("other=1", "reset"));
    CHECK_FALSE(QueryHasFlag("", "reset"));
}

TEST_CASE("QueryParam extracts exact parameter values", "[uwp][probe]") {
    CHECK(QueryParam("limit=50&filter=shell", "limit") == "50");
    CHECK(QueryParam("limit=50&filter=shell", "filter") == "shell");
    CHECK(QueryParam("a=1&aa=2", "aa") == "2");
    CHECK(QueryParam("barekey&a=1", "barekey").empty());
    CHECK(QueryParam("a=1", "missing").empty());
}

TEST_CASE("ComputeWindowSummary handles empty and unsorted sample windows", "[uwp][probe]") {
    const auto empty = ComputeWindowSummary({}, 42.5);
    CHECK(empty.sampleCount == 0);
    CHECK(empty.avg == Approx(0.0));
    CHECK(empty.maxSinceReset == Approx(42.5));

    std::vector<double> samples;
    for (int i = 100; i >= 1; --i) {
        samples.push_back(static_cast<double>(i));
    }
    const auto s = ComputeWindowSummary(samples, 250.0);
    CHECK(s.sampleCount == 100);
    CHECK(s.avg == Approx(50.5));
    CHECK(s.min == Approx(1.0));
    CHECK(s.p50 == Approx(50.0));
    CHECK(s.p95 == Approx(95.0));
    CHECK(s.p99 == Approx(99.0));
    CHECK(s.windowMax == Approx(100.0));
    CHECK(s.maxSinceReset == Approx(250.0));
}
