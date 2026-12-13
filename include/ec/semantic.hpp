#pragma once
#include "ec/pipeline.hpp"

#include <charconv>
#include <limits>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>

using namespace ec;

struct Scope
{
    std::size_t id;
    std::unordered_map<std::string, std::size_t> names;
};

class SemanticAnalyzer
{
    const Program& _program;
    Analysis _analysis{};
    std::unordered_map<std::string, std::size_t> _functions;
    std::vector<Scope> _scopes;
    std::size_t _nextScope = 0;
    ReturnType _returnType;

public:
    explicit SemanticAnalyzer(const Program& program) : _program(program) {}
    Analysis run();

private:
    void registerFunctions();
    void validateEntryPoint();
    void enterScope() { _scopes.push_back({ _nextScope++, {} }); }
    void leaveScope() { _scopes.pop_back(); }
    void declareVariable(const Variable& var);
    std::optional<std::size_t> lookup(const std::string& name) const;
    void initializer(const Declaration& decl);
    void function(const Function& fn);

    // true se il controllo puo' raggiungere l'istruzione successiva.
    bool block(const Block& node);
    bool statement(StmtId id);
    bool body(StmtId id);
    bool alwaysTrue(ExprId id) const;

    const Expression& expr(ExprId id) const { return _program.expressions.at(id.index); }
    ExpressionInfo expression(ExprId id);
    ExpressionInfo infer(const Expression& e);
    Scalar requireScalar(ExprId id);
    Scalar requireTarget(ExprId id);
    ExpressionInfo call(const Call& node, const Location& where);
};