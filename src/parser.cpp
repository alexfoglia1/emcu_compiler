#include "ec/parser.hpp"
#include <limits>
#include <fstream>

const ec::Token& Parser::advance()
{
    const auto& token = peek();
    if (!isAtEnd()) ++_cursor;
    return token;
}

bool Parser::match(K kind)
{
    if (!check(kind)) return false;
    advance();
    return true;
}

bool Parser::matchOperator(std::string_view op)
{
    if (!check(K::Operator) || peek().spelling != op) return false;
    advance();
    return true;
}

[[noreturn]] void Parser::fail(const std::string& message) const
{
    const auto found = isAtEnd() ? "end of file" : "'" + peek().spelling + "'";
    throw ec::Diagnostic{ peek().where, message + ", found " + found };
}

const ec::Token& Parser::expect(K kind, const std::string& message)
{
    if (!check(kind)) fail(message);
    return advance();
}

ec::StmtId Parser::addStatement(ec::Statement statement)
{
    const ec::StmtId id{ _program.statements.size() };
    _program.statements.push_back(std::move(statement));
    return id;
}

ec::ExprId Parser::addExpression(ec::Expression expression)
{
    const ec::ExprId id{ _program.expressions.size() };
    _program.expressions.push_back(std::move(expression));
    return id;
}

ec::Result<ec::Program> Parser::parse()
{
    try
    {
        if (_tokens.empty() || _tokens.back().kind != K::End)
        {
            const auto where = _tokens.empty() ? ec::Location{ {}, 1, 1 } : _tokens.back().where;
            throw ec::Diagnostic{ where, "Missing End token from lexer" };
        }

        while (!isAtEnd())
        {
            if (check(K::Embed)) _program.globals.push_back(parseEmbed());
            else if (check(K::Void)) _program.functions.push_back(parseFunction());
            else if (startsType())
            {
                const auto saved = _cursor;
                parseType();
                expect(K::Identifier, "Expected declaration name");
                const bool function = check(K::LeftParen);
                _cursor = saved;
                if (function) _program.functions.push_back(parseFunction());
                else _program.globals.push_back(parseDeclaration());
            }
            else
                fail("Expected a function or global declaration");
        }

        if (_cursor + 1 != _tokens.size()) fail("Premature End token");
        return std::move(_program);
    }
    catch (const ec::Diagnostic& diagnostic)
    {
        return std::vector<ec::Diagnostic>{diagnostic};
    }
}

ec::ObjectType Parser::parseType()
{
    static const std::unordered_map<std::string, ec::Scalar> types{
        {"int8_t", ec::Scalar::Int8},     {"uint8_t", ec::Scalar::UInt8},
        {"int16_t", ec::Scalar::Int16},   {"uint16_t", ec::Scalar::UInt16},
        {"int", ec::Scalar::Int32},
        {"int32_t", ec::Scalar::Int32},   {"uint32_t", ec::Scalar::UInt32},
        {"char", ec::Scalar::Char}
    };

    ec::ObjectType t{};
    if (match(K::Volatile)) t.volatileMask = 1;
    const auto& token = expect(K::TypeName, "Expected type name");
    const auto it = types.find(token.spelling);
    if (it == types.end())
        throw ec::Diagnostic{token.where, "Unknown type '" + token.spelling + "'"};
    t.element = it->second;
    if (match(K::Volatile)) t.volatileMask = 1;
    while (matchOperator("*"))
    {
        if (++t.pointerDepth > 62) fail("Too many pointer levels");
        if (match(K::Volatile)) t.volatileMask |= std::uint64_t{1} << t.pointerDepth;
    }
    return t;
}

std::uint32_t Parser::parseArraySize()
{
    const auto& token = expect(K::IntegerLiteral, "Expected array size");
    std::string_view value = token.spelling;
    int base = 10;
    if (value.substr(0, 2) == "0x" || value.substr(0, 2) == "0X")
    {
        base = 16;
        value.remove_prefix(2);
    }

    std::uint32_t size = 0;
    const auto end = value.data() + value.size();
    const auto [ptr, error] = std::from_chars(value.data(), end, size, base);
    if (error != std::errc{} || ptr != end || size == 0)
        throw ec::Diagnostic{ token.where, "Invalid array size '" + token.spelling + "'" };
    return size;
}

ec::Variable Parser::parseVariable(bool allowInference)
{
    ec::Variable variable{};
    variable.where = peek().where;
    variable.type = parseType();
    variable.name = expect(K::Identifier, "Expected variable name").spelling;
    if (match(K::LeftBracket))
    {
        // Zero is a temporary marker for [] and cannot be written as [0].
        if (!allowInference && check(K::RightBracket))
            ++variable.type.pointerDepth; // Unsized array parameter.
        else variable.type.extent = allowInference && check(K::RightBracket) ? 0u : parseArraySize();
        expect(K::RightBracket, "Expected ']'");
    }
    return variable;
}

// Una dichiarazione globale va in globals. Una locale diventa uno Statement.
ec::StringInitializer Parser::parseStringInitializer()
{
    const auto& token = expect(K::StringLiteral, "Expected string literal");
    ec::StringInitializer result{token.where, {}};
    const auto& text = token.spelling;
    for (std::size_t i = 1; i + 1 < text.size(); ++i)
    {
        char c = text[i];
        if (c == '\\')
        {
            auto where = token.where;
            where.column += i;
            switch (c = text[++i])
            {
            case '0': c = '\0'; break;
            case 'a': c = '\a'; break;
            case 'b': c = '\b'; break;
            case 't': c = '\t'; break;
            case 'n': c = '\n'; break;
            case 'v': c = '\v'; break;
            case 'f': c = '\f'; break;
            case 'r': c = '\r'; break;
            case '\\': case '\'': case '"': case '?': break;
            default: throw ec::Diagnostic{where, "Unsupported string escape"};
            }
        }
        result.bytes.push_back(c);
    }
    result.bytes.push_back('\0');
    if (result.bytes.size() > std::numeric_limits<std::uint32_t>::max())
        throw ec::Diagnostic{token.where, "String initializer too large"};
    return result;
}

ec::Declaration Parser::parseEmbed()
{
    const auto& where = advance().where;
    const auto& name = expect(K::Identifier, "Expected #embed array name");
    const auto& file = expect(K::StringLiteral, "Expected quoted #embed path");
    if (name.where.line != where.line || file.where.line != where.line ||
        (!isAtEnd() && peek().where.line == where.line))
        throw ec::Diagnostic{where, "Expected #embed name \"path\" on its own line"};

    // Paths are literal, so Windows backslashes are not string escapes.
    const auto raw = file.spelling.substr(1, file.spelling.size() - 2);
    if (raw.empty() || raw.find('\0') != std::string::npos)
        throw ec::Diagnostic{file.where, "Invalid #embed path"};
    const auto path = where.path.parent_path() / std::filesystem::u8path(raw);
    std::error_code err;
    if (!std::filesystem::is_regular_file(path, err))
        throw ec::Diagnostic{file.where, "Cannot open #embed file '" + raw + "'"};
    const auto size = std::filesystem::file_size(path, err);
    if (err || !size || size > 65536)
        throw ec::Diagnostic{file.where, "Empty or oversized #embed file '" + raw + "'"};
    std::string bytes(static_cast<std::size_t>(size), '\0');
    std::ifstream input(path, std::ios::binary);
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size)) ||
        input.peek() != std::char_traits<char>::eof() || input.bad())
        throw ec::Diagnostic{file.where, "Cannot read #embed file '" + raw + "'"};
    const ec::ObjectType type{ec::Scalar::UInt8, static_cast<std::uint32_t>(size)};
    return {{name.where, type, name.spelling}, std::nullopt, std::nullopt, std::move(bytes)};
}

ec::Declaration Parser::parseDeclaration()
{
    ec::Declaration declaration{ parseVariable(true), std::nullopt };
    if (matchOperator("="))
    {
        if (check(K::StringLiteral))
            declaration.stringInitializer = parseStringInitializer();
        else
            declaration.initializer = parseExpression();
    }
    auto& extent = declaration.variable.type.extent;
    if (extent && *extent == 0)
    {
        if (!declaration.stringInitializer)
            fail("Unsized array requires a string initializer");
        extent = static_cast<std::uint32_t>(declaration.stringInitializer->bytes.size());
    }
    expect(K::Semicolon, "Expected ';'");
    return declaration;
}

ec::Function Parser::parseFunction()
{
    ec::Function function{};
    function.where = peek().where;
    if (!match(K::Void)) function.result = parseType();
    function.name = expect(K::Identifier, "Expected function name").spelling;
    expect(K::LeftParen, "Expected '('");
    if (!check(K::RightParen))
    {
        do
        {
            function.parameters.push_back(parseVariable());
        } while (match(K::Comma));
    }
    expect(K::RightParen, "Expected ')'");
    function.body = parseBlock();
    return function;
}

ec::StmtId Parser::parseStatement()
{
    switch (peek().kind)
    {
    case K::Volatile:
    case K::TypeName:
    {
        const auto where = peek().where;
        return addStatement({ where, parseDeclaration() });
    }
    case K::LeftBrace: return parseBlock();
    case K::If:        return parseIf();
    case K::While:     return parseWhile();
    case K::For:       return parseFor();
    case K::Return:    return parseReturn();
    case K::Else:      fail("Unexpected 'else' without matching 'if'");
    case K::Semicolon:
        // Il modello non ha EmptyStatement. Un blocco vuoto rappresenta il no-op.
        return addStatement({ advance().where, ec::Block{} });
    default:           return parseExpressionStatement();
    }
}

ec::StmtId Parser::parseBlock()
{
    const auto& opening = expect(K::LeftBrace, "Expected '{'");
    ec::Block block{};
    while (!check(K::RightBrace) && !isAtEnd())
        block.statements.push_back(parseStatement());
    expect(K::RightBrace, "Expected '}'");
    return addStatement({ opening.where, std::move(block) });
}

ec::ExprId Parser::parseParenthesized()
{
    expect(K::LeftParen, "Expected '('");
    const auto expression = parseExpression();
    expect(K::RightParen, "Expected ')'");
    return expression;
}

ec::StmtId Parser::parseIf()
{
    const auto& keyword = expect(K::If, "Expected 'if'");
    ec::If node{};
    node.condition = parseParenthesized();
    node.thenBranch = parseStatement();
    // L'if piu' interno consuma per primo l'eventuale else.
    if (match(K::Else)) node.elseBranch = parseStatement();
    return addStatement({ keyword.where, node });
}

ec::StmtId Parser::parseWhile()
{
    const auto& keyword = expect(K::While, "Expected 'while'");
    const auto condition = parseParenthesized();
    const auto body = parseStatement();
    return addStatement({ keyword.where, ec::While{condition, body} });
}

ec::StmtId Parser::parseFor()
{
    const auto& keyword = expect(K::For, "Expected 'for'");
    ec::For node{};
    expect(K::LeftParen, "Expected '('");

    // Il primo ';' viene consumato qui o dalla dichiarazione/espressione.
    if (!match(K::Semicolon))
        node.init = startsType() ? parseStatement() : parseExpressionStatement();

    if (!check(K::Semicolon)) node.condition = parseExpression();
    expect(K::Semicolon, "Expected ';' after for condition");

    if (!check(K::RightParen)) node.step = parseExpression();
    expect(K::RightParen, "Expected ')' after for clauses");
    node.body = parseStatement();
    return addStatement({ keyword.where, node });
}

ec::StmtId Parser::parseReturn()
{
    const auto& keyword = expect(K::Return, "Expected 'return'");
    ec::Return node{};
    if (!check(K::Semicolon)) node.value = parseExpression();
    expect(K::Semicolon, "Expected ';' after return");
    return addStatement({ keyword.where, node });
}

ec::StmtId Parser::parseExpressionStatement()
{
    const auto where = peek().where;
    const auto expr = parseExpression();
    expect(K::Semicolon, "Expected ';' after expression");
    return addStatement({ where, ec::ExpressionStatement{expr} });
}

// Priorita' crescenti. Zero indica un token che termina l'espressione binaria.
int precedence(std::string_view op)
{
    if (op == "||") return 1;
    if (op == "&&") return 2;
    if (op == "|")  return 3;
    if (op == "^")  return 4;
    if (op == "&")  return 5;
    if (op == "==" || op == "!=") return 6;
    if (op == "<" || op == "<=" || op == ">" || op == ">=") return 7;
    if (op == "<<" || op == ">>") return 8;
    if (op == "+" || op == "-") return 9;
    if (op == "*" || op == "/" || op == "%") return 10;
    return 0;
}

ec::ExprId Parser::parseExpression()
{
    const auto target = parseBinary(1);
    const auto& op = peek();
    if (!matchOperator("=")) return target;

    // Associativita' destra: a = (b = c). L'analisi semantica verifica il target.
    const auto value = parseExpression();
    return addExpression({ op.where, ec::Assignment{target, value} });
}

ec::ExprId Parser::parseBinary(int minPrecedence)
{
    auto lhs = parseUnary();
    while (check(K::Operator))
    {
        const int priority = precedence(peek().spelling);
        if (priority < minPrecedence) break;
        const auto& op = advance();
        // Gli operatori di pari precedenza restano nel ciclo esterno.
        const auto rhs = parseBinary(priority + 1);
        lhs = addExpression({ op.where, ec::Binary{op.spelling, lhs, rhs} });
    }
    return lhs;
}

ec::ExprId Parser::parseUnary()
{
    const auto& op = peek();
    if (check(K::LeftParen) && (_tokens.at(_cursor + 1).kind == K::TypeName ||
                               _tokens.at(_cursor + 1).kind == K::Volatile))
    {
        advance();
        const auto type = parseType();
        expect(K::RightParen, "Expected ')' after cast type");
        const auto operand = parseUnary();
        return addExpression({op.where, ec::Cast{type, operand}});
    }
    const auto& s = op.spelling;
    if (check(K::Operator) &&
        (s == "*" || s == "&" || s == "+" || s == "-" || s == "!" || s == "~" || s == "++" || s == "--"))
    {
        advance();
        const auto operand = parseUnary();
        return addExpression({ op.where, ec::Unary{s, operand} });
    }
    return parsePostfix();
}

ec::ExprId Parser::parsePostfix()
{
    auto expr = parsePrimary();
    while (check(K::LeftBracket))
    {
        const auto& bracket = advance();
        const auto index = parseExpression();
        expect(K::RightBracket, "Expected ']'");
        expr = addExpression({ bracket.where, ec::Subscript{expr, index} });
    }

    // Unary non ha un flag postfix. Manteniamo distinti i++ e ++i nell'AST.
    if (check(K::Operator) && (peek().spelling == "++" || peek().spelling == "--"))
    {
        const auto& op = advance();
        expr = addExpression({ op.where, ec::Unary{"post" + op.spelling, expr} });
    }
    return expr;
}

ec::ExprId Parser::parseCall(const ec::Token& name)
{
    ec::Call call{ name.spelling, {} };
    expect(K::LeftParen, "Expected '('");
    if (!check(K::RightParen))
    {
        do
        {
            call.arguments.push_back(parseExpression());
        } while (match(K::Comma));
    }
    expect(K::RightParen, "Expected ')' after arguments");
    return addExpression({ name.where, std::move(call) });
}

ec::ExprId Parser::parsePrimary()
{
    const auto& token = peek();
    switch (token.kind)
    {
    case K::IntegerLiteral:
    case K::CharacterLiteral:
        advance();
        return addExpression({ token.where, ec::Literal{token.spelling} });
    case K::Identifier:
        advance();
        if (check(K::LeftParen)) return parseCall(token);
        return addExpression({ token.where, ec::Name{token.spelling} });
    case K::LeftParen:
        return parseParenthesized();
    default:
        fail("Expected expression");
    }
}