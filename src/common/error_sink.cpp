#include "compiler/common/error_sink.h"

#include <algorithm>
#include <sstream>

namespace compiler
{

    ErrorSink::ErrorSink(bool dedupeByLine)
        : dedupeByLine_(dedupeByLine)
    {
    }

    void ErrorSink::put(int line, char type)
    {
        if (dedupeByLine_)
        {
            if (usedLines_.find(line) != usedLines_.end())
                return;
            usedLines_.insert(line);
        }

        items_.push_back(std::make_pair(line, type));
    }

    std::string ErrorSink::format(bool sorted) const
    {
        std::vector<std::pair<int, char>> ordered = items_;
        if (sorted)
            std::sort(ordered.begin(), ordered.end());

        std::ostringstream out;
        for (size_t i = 0; i < ordered.size(); i++)
        {
            out << ordered[i].first << ' ' << ordered[i].second << '\n';
        }
        return out.str();
    }

} // namespace compiler
