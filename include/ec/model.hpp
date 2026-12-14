#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace ec {

struct SourceFile {
    std::filesystem::path path;
    std::string bytes;
};

struct Location {
    std::filesystem::path path;
    std::size_t line;    // Da 1
    std::size_t column;  // Da 1
};

struct Diagnostic {
    Location where;
    std::string message;
};

// Convenzione proposta: ogni fase restituisce un valore oppure gli errori.
template<class T>
using Result = std::variant<T, std::vector<Diagnostic>>;

enum class Directive { Include, Define, Embed };

struct SourceLine {
    Location origin;
    std::string text;
};

using TranslationUnit = std::vector<SourceLine>;

enum class Scalar {
    Int8, UInt8, Int16, UInt16, Int32, UInt32, Char
};

struct ObjectType {
    Scalar element;
    std::optional<std::uint32_t> extent; // Assente per uno scalare
    std::uint32_t pointerDepth = 0;
    std::uint64_t volatileMask = 0; // bit 0: base type, bit n: nth pointer

    Scalar representation() const { return pointerDepth ? Scalar::UInt32 : element; }
    ObjectType asValue() const
    {
        auto result = *this;
        if (result.extent)
        {
            result.extent.reset();
            ++result.pointerDepth;
        }
        else result.volatileMask &= ~(std::uint64_t{1} << pointerDepth);
        return result;
    }
    ObjectType dereferenced() const
    {
        auto result = asValue();
        --result.pointerDepth; // Caller has checked that the value is a pointer.
        return result;
    }
    bool operator!=(const ObjectType& other) const
    {
        return element != other.element || extent != other.extent ||
               pointerDepth != other.pointerDepth || volatileMask != other.volatileMask;
    }
    bool operator==(const ObjectType& other) const { return !(*this != other); }
};

using ReturnType = std::optional<ObjectType>; // Assente per void

enum class TokenKind {
    Embed, Identifier, IntegerLiteral, CharacterLiteral, StringLiteral, TypeName, Volatile, Void,
    If, Else, While, For, Return,
    LeftParen, RightParen, LeftBrace, RightBrace, LeftBracket, RightBracket,
    Semicolon, Comma, Operator, End
};

struct Token {
    Location where;
    TokenKind kind;
    std::string spelling;
};

// Indici nelle due tabelle di Program. Evitano puntatori invalidati dai resize.
struct ExprId { std::size_t index; };
struct StmtId { std::size_t index; };

struct Literal { std::string spelling; };
struct Name { std::string identifier; };
struct Subscript { ExprId array; ExprId index; };
struct Cast { ObjectType type; ExprId operand; };
struct Unary { std::string op; ExprId operand; };
struct Binary { std::string op; ExprId lhs; ExprId rhs; };
struct Assignment { ExprId target; ExprId value; };
struct Call { std::string function; std::vector<ExprId> arguments; };

struct Expression {
    Location where;
    std::variant<Literal, Name, Subscript, Cast, Unary, Binary, Assignment, Call> node;
};

struct Variable {
    Location where;
    ObjectType type;
    std::string name;
};

struct StringInitializer {
    Location where;
    std::string bytes; // Decoded bytes including the final NUL
};

struct Declaration {
    Variable variable;
    std::optional<ExprId> initializer;
    std::optional<StringInitializer> stringInitializer{};
    std::optional<std::string> embeddedBytes{}; // Raw global uint8_t array, no terminator
};
struct ExpressionStatement { ExprId expression; };
struct Block { std::vector<StmtId> statements; };

// else if equivale a un altro If nel ramo alternativo.
struct If {
    ExprId condition;
    StmtId thenBranch;
    std::optional<StmtId> elseBranch;
};

struct While { ExprId condition; StmtId body; };
struct For {
    std::optional<StmtId> init; // Dichiarazione o espressione
    std::optional<ExprId> condition;
    std::optional<ExprId> step;
    StmtId body;
};

struct Return { std::optional<ExprId> value; };

struct Statement {
    Location where;
    std::variant<Declaration, ExpressionStatement, Block, If, While, For, Return> node;
};

struct Function {
    Location where;
    ReturnType result;
    std::string name;
    std::vector<Variable> parameters;
    StmtId body;
};

struct Program {
    std::vector<Expression> expressions;
    std::vector<Statement> statements;
    std::vector<Declaration> globals;
    std::vector<Function> functions;
};

} // namespace ec
