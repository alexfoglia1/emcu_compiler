#include <regex>
#include <cctype>
#include <string>
#include <sstream>

#include "ec/pipeline.hpp"
#include "ec/semantic.hpp"
#include "ec/parser.hpp"
#include "ec/storage.hpp"
#include "ec/emitter.hpp"


static const std::regex embedPrefix(R"(^\s*(#embed)\b)");
static const std::regex defineRegex(R"(^\s*#define\s+([a-zA-Z_][a-zA-Z0-9_]*)\s+(.+)$)");


static const std::unordered_map<std::string, ec::TokenKind> keywords =
{
    {"volatile", ec::TokenKind::Volatile},
    {"void",     ec::TokenKind::Void},
    {"if",       ec::TokenKind::If},
    {"else",     ec::TokenKind::Else},
    {"while",    ec::TokenKind::While},
    {"for",      ec::TokenKind::For},
    {"return",   ec::TokenKind::Return},

    {"int8_t",   ec::TokenKind::TypeName},
    {"uint8_t",  ec::TokenKind::TypeName},
    {"int16_t",  ec::TokenKind::TypeName},
    {"uint16_t", ec::TokenKind::TypeName},
    {"int",      ec::TokenKind::TypeName},
    {"int32_t",  ec::TokenKind::TypeName},
    {"uint32_t", ec::TokenKind::TypeName},
    {"char",     ec::TokenKind::TypeName}
};

static const std::vector<std::pair<ec::TokenKind, std::regex>> tokenRegex =
{
    {ec::TokenKind::IntegerLiteral,   std::regex(R"(0[xX][0-9a-fA-F]+|[0-9]+)")},
    {ec::TokenKind::CharacterLiteral, std::regex(R"('(?:\\.|[^'\\])')")},
    {ec::TokenKind::Identifier,       std::regex(R"([a-zA-Z_][a-zA-Z0-9_]*)")},

    {ec::TokenKind::LeftParen,        std::regex(R"(\()")},
    {ec::TokenKind::RightParen,       std::regex(R"(\))")},
    {ec::TokenKind::LeftBrace,        std::regex(R"(\{)")},
    {ec::TokenKind::RightBrace,       std::regex(R"(\})")},
    {ec::TokenKind::LeftBracket,      std::regex(R"(\[)")},
    {ec::TokenKind::RightBracket,     std::regex(R"(\])")},
    {ec::TokenKind::Semicolon,        std::regex(R"(;)")},
    {ec::TokenKind::Comma,            std::regex(R"(,)")},

    {ec::TokenKind::Operator,         std::regex(R"(==|!=|<=|>=|\+\+|--|&&|\|\||<<|>>|[+\-*/%=<>!&|^~])")}
};

static std::vector<std::pair<std::size_t, std::string>> extract_identifiers(const std::string& line)
{
    std::vector<std::pair<std::size_t, std::string>> identifiers;
    // A macro name is never expanded inside quoted text or a numeric token.
    std::size_t i = 0;
    while (i < line.size())
    {
        const char c = line[i++];
        if (c == '"' || c == '\'')
        {
            while (i < line.size())
            {
                const char ch = line[i++];
                if (ch == c) break;
                if (ch == '\\' && i < line.size()) ++i;
            }
        }
        else if (c == '_' || std::isalnum(static_cast<unsigned char>(c)))
        {
            const auto start = i - 1;
            while (i < line.size() && (line[i] == '_' ||
                   std::isalnum(static_cast<unsigned char>(line[i])))) ++i;
            if (!std::isdigit(static_cast<unsigned char>(c)))
                identifiers.emplace_back(start, line.substr(start, i - start));
        }
    }

    return identifiers;
}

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

        // Treat the resource name and path literally, even if they contain macros.
        if (std::regex_search(line, match, embedPrefix))
            unit.push_back({{root.path, lineNumber, 1}, line});
        else if (std::regex_match(line, match, defineRegex))
        {
            std::string name = match[1].str();
            std::string value = match[2].str();

            _mDefines[name] = value;
        }
        else
        {
            expanded_line.origin = { root.path, lineNumber, 1 };
            std::size_t lastPos = 0;

            for (const auto& [position, identifier] : extract_identifiers(line))
            {
                expanded_line.text.append(line, lastPos, position - lastPos);
                if (auto def = _mDefines.find(identifier); def != _mDefines.end())
                {
                    expanded_line.text += def->second;
                }
                else
                {
                    expanded_line.text += identifier;
                }
                lastPos = position + identifier.length();
            }

            expanded_line.text.append(line, lastPos, std::string::npos);
            unit.push_back(std::move(expanded_line));
        }

    }

    return unit;
}

ec::Result<ec::Tokens> ec::tokenize(const ec::TranslationUnit& unit)
{
    ec::Tokens tokens;
    std::vector<ec::Diagnostic> diagnostics;

    for (auto& line : unit)
    {
        std::size_t cursor = 0;
        std::smatch prefix;
        const bool embed = std::regex_search(line.text, prefix, embedPrefix);
        if (embed)
        {
            cursor = prefix.length();
            tokens.push_back({{line.origin.path, line.origin.line, static_cast<std::size_t>(prefix.position(1)) + 1},
                              TokenKind::Embed, "#embed"});
        }

        while (cursor < line.text.size())
        {
            if (std::isspace(static_cast<unsigned char>(line.text[cursor])))
            {
                ++cursor;
                continue;
            }

            // Linear scan to avoid regex recursion on long strings.
            if (line.text[cursor] == '"')
            {
                const auto start = cursor++;
                auto where = line.origin;
                where.column += start;
                while (cursor < line.text.size() && line.text[cursor] != '"')
                {
                    if (line.text[cursor] == '\\' && cursor + 1 < line.text.size())
                        ++cursor;
                    ++cursor;
                }
                if (cursor == line.text.size())
                    return std::vector<ec::Diagnostic>{{where, "Unterminated string literal"}};
                ++cursor;
                ec::Token token{};
                token.kind = ec::TokenKind::StringLiteral;
                token.where = where;
                token.spelling = line.text.substr(start, cursor - start);
                tokens.push_back(std::move(token));
                continue;
            }

            bool matched = false;
            for (const auto& [kind, regex] : tokenRegex)
            {
                std::smatch match;

                if (std::regex_search(line.text.cbegin() + cursor, line.text.cend(), match, regex, std::regex_constants::match_continuous))
                {
                    ec::Token token;

                    token.where = {
                        line.origin.path,
                        line.origin.line,
                        cursor + 1
                    };

                    token.spelling = match.str();
                    token.kind = kind;

                    if (kind == ec::TokenKind::Identifier)
                    {
                        if (auto it = keywords.find(token.spelling);
                            it != keywords.end())
                        {
                            token.kind = it->second;
                        }
                    }

                    tokens.push_back(std::move(token));

                    cursor += match.length();
                    matched = true;
                    break;
                }
            }

            if (!matched)
            {
                diagnostics.push_back({
                    {line.origin.path, line.origin.line, cursor + 1},
                    embed ? "Expected #embed name followed by a quoted path" : "Unexpected character"
                    });

                ++cursor;
            }
        }
    }

   if (!diagnostics.empty())
        return diagnostics;

    ec::Token endToken{};

    endToken.kind = ec::TokenKind::End;

    if (!unit.empty())
    {
        endToken.where = {
            unit.back().origin.path,
            unit.back().origin.line,
            unit.back().text.size() + 1
        };
    }

    tokens.push_back(std::move(endToken));

    return tokens;
}

ec::Result<ec::Program> ec::parse(const ec::Tokens& tokens)
{
    return Parser(tokens).parse();
}

ec::Result<ec::Analysis> ec::analyze(const ec::Program& program)
{
    try
    {
        return SemanticAnalyzer(program).run();
    }
    catch (const ec::Diagnostic& diagnostic)
    {
        return std::vector<ec::Diagnostic>{diagnostic};
    }
}


ec::Result<ec::emcu::Layout> ec::emcu::planStorage(const ec::Program& program, const ec::Analysis& analysis)
{
    try
    {
        return LayoutPlanner(program, analysis).run();
    }
    catch (const ec::Diagnostic& diagnostic)
    {
        return std::vector<ec::Diagnostic>{diagnostic};
    }
}


ec::Result<ec::emcu::Assembly> ec::emcu::emitAssembly(const ec::Program& program, const ec::Analysis& analysis, const ec::emcu::Layout& layout, const ec::emcu::Target& target)
{
    try
    {
        return Emitter(program, analysis, layout, target).run();
    }
    catch (const ec::Diagnostic& diagnostic)
    {
        return std::vector<ec::Diagnostic>{diagnostic};
    }
    catch (const std::out_of_range&)
    {
        return std::vector<ec::Diagnostic>{{{{}, 1, 1}, "Invalid AST or layout index"}};
    }
    catch (const std::bad_optional_access&)
    {
        return std::vector<ec::Diagnostic>{{{{}, 1, 1}, "Missing expression type or symbol"}};
    }
}