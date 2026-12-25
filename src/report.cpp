// report.cpp -- see report.h

#include "report.h"
#include <cstdarg>
#include <io.h>

static std::string Format(const char* fmt, va_list a)
{
    va_list b;
    va_copy(b, a);
    int n = vsnprintf(nullptr, 0, fmt, b);
    va_end(b);
    std::string s(n > 0 ? n + 1 : 1, '\0');
    if (n > 0) vsnprintf(&s[0], s.size(), fmt, a);
    s.pop_back();
    return s;
}

void Print(Report* r, const char* fmt, ...)
{
    if (!r) return;
    va_list a;
    va_start(a, fmt);
    r->Add(Format(fmt, a));
    va_end(a);
}

void PrintOnce(Report* r, const char* fmt, ...)
{
    if (!r || !r->file) return;
    va_list a;
    va_start(a, fmt);
    vfprintf(r->file, fmt, a);
    va_end(a);
}

void Report::Add(const std::string& s)
{
    text += s;
    if (file) fwrite(s.data(), 1, s.size(), file);
}

Report::Mark Report::Here()
{
    Mark m = {text.size(), 0};
    if (file)
    {
        fflush(file);
        m.file = _filelength(_fileno(file));
    }
    return m;
}

void Report::BackTo(const Mark& m)
{
    text.resize(m.text);
    if (!file) return;
    fflush(file);
    _chsize(_fileno(file), m.file);
    fseek(file, 0, SEEK_END);
}
