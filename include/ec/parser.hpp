#pragma once

#include <charconv>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>

#include "ec/model.hpp"
#include "ec/pipeline.hpp"

using K = ec::TokenKind;

class Parser
{
    const ec::Tokens& _tokens;
    std::size_t _cursor = 0;
    ec::Program _program;

    public:
        explicit Parser(const ec::Tokens& tokens) : _tokens(tokens) {}
        ec::Result<ec::Program> parse();

    private:
        const ec::Token& peek() const { return _tokens.at(_cursor); }
        bool check(K kind) const { return peek().kind == kind; }
        bool isAtEnd() const { return check(K::End); }
        const ec::Token& advance();
        bool match(K kind);
        bool matchOperator(std::string_view op);
        const ec::Token& expect(K kind, const std::string& message);
        [[noreturn]] void fail(const std::string& message) const;

        ec::StmtId addStatement(ec::Statement statement);
        ec::ExprId addExpression(ec::Expression expression);

        ec::ObjectType parseType();
        bool startsType() const { return check(K::TypeName) || check(K::Volatile); }
        std::uint32_t parseArraySize();
        ec::Variable parseVariable(bool allowInference = false);
        ec::StringInitializer parseStringInitializer();
        ec::Declaration parseEmbed();
        ec::Declaration parseDeclaration();
        ec::Function parseFunction();
        ec::StmtId parseStatement();
        ec::StmtId parseBlock();
        ec::StmtId parseIf();
        ec::StmtId parseWhile();
        ec::StmtId parseFor();
        ec::StmtId parseReturn();
        ec::StmtId parseExpressionStatement();
        ec::ExprId parseParenthesized();

        ec::ExprId parseExpression();
        ec::ExprId parseBinary(int minPrecedence);
        ec::ExprId parseUnary();
        ec::ExprId parsePostfix();
        ec::ExprId parsePrimary();
        ec::ExprId parseCall(const ec::Token& name);
};