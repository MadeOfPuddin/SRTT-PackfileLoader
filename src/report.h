#pragma once
// The loader's log while it merges. What Print writes is also kept as text, so that a start that finds nothing
// changed can write the same report again (merge_cache.h). PrintOnce is for lines that are only true for this run
// (times, "unchanged"): they go to the log file only.

#include <cstdio>
#include <string>

struct Report
{
    FILE* file = nullptr;
    std::string text;

    struct Mark { size_t text; long file; };
    Mark Here();
    void BackTo(const Mark& m);     // forgets everything printed since, in the log file too
    void Add(const std::string& s); // text that is complete already
};

// r may be null: nothing is printed then
void Print(Report* r, const char* fmt, ...);
void PrintOnce(Report* r, const char* fmt, ...);
