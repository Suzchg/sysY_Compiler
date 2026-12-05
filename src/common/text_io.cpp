#include "compiler/common/text_io.h"

#include <fstream>
#include <sstream>
#include <stdexcept>

namespace compiler
{

    std::string readFile(const std::string &path)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
        {
            throw std::runtime_error("cannot open file: " + path);
        }

        std::ostringstream content;
        content << in.rdbuf();
        return content.str();
    }

} // namespace compiler
