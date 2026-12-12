#include "ec/pipeline.hpp"
#include <regex>
#include <string>
#include <sstream>
#include <regex>
#include <unordered_map>


static const std::regex defineRegex(R"(^\s*#define\s+([a-zA-Z_][a-zA-Z0-9_]*)\s+(.+)$)");
static const std::regex identifierRegex(R"([a-zA-Z_][a-zA-Z0-9_]*)");

ec::Result<ec::TranslationUnit> ec::preprocess(const ec::SourceFile& root)
{
    ec::TranslationUnit unit;
    std::vector<ec::Diagnostic> diagnostics;

    std::istringstream stream(root.bytes);
    std::string line;
    std::size_t lineNumber = 0;
    std::unordered_map<std::string, std::string> _mDefines;

    while (std::getline(stream, line))
    {
        ++lineNumber;

        if (!line.empty() && line.back() == '\r')
            line.pop_back();

        std::smatch match;

        ec::SourceLine expanded_line;

        if (std::regex_match(line, match, defineRegex))
        {
            std::string name = match[1].str();
            std::string value = match[2].str();

            _mDefines[name] = value;
        }
        else
        {
            expanded_line.origin = { root.path, lineNumber, 1 };
            std::size_t lastPos = 0;

            auto begin = std::sregex_iterator(line.begin(), line.end(), identifierRegex);
            auto end = std::sregex_iterator();
            for (auto it = begin; it != end; ++it)
            {
                const std::smatch& idmatch = *it;
                std::string identifier = idmatch.str();

                expanded_line.text.append(line, lastPos, idmatch.position() - lastPos);

                if (auto def = _mDefines.find(identifier); def != _mDefines.end())
                {
                    expanded_line.text += def->second;
                }
                else
                {
                    expanded_line.text += identifier;
                }

                lastPos = idmatch.position() + idmatch.length();
            }

            expanded_line.text.append(line, lastPos);
            unit.push_back(expanded_line);
        }
    }

    return unit;
}