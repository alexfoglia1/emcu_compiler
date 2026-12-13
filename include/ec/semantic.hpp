#pragma once
#include "ec/pipeline.hpp"

#include <charconv>
#include <map>
#include <set>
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
    ExpressionInfo infer(ExprId id);
    Scalar requireScalar(ExprId id);
    ObjectType requireTarget(ExprId id);
    ObjectType valueType(ExprId id);
    bool nullConstant(ExprId id) const;
    void checkConversion(const ObjectType& target, ExprId source);
    ExpressionInfo call(const Call& node, ExprId id);
    ExpressionInfo checkArguments(const Call& node, const Location& where,
                                  const Function& fn, std::size_t skip);
};

// Propagate possible IVT contents in execution order, independently of the
// order of function definitions. Only vectors written by this program matter.
class InterruptFlow
{
    using Targets = std::set<std::size_t>;
    using Table = std::map<std::uint32_t, Targets>;
    using State = std::optional<Table>; // nullopt = unreachable
    using Context = std::pair<std::size_t, Table>;
    const Program& p;
    Analysis& analysis;
    const std::unordered_map<std::string, std::size_t>& functions;
    std::map<Context, State> exits;
    std::map<std::size_t, std::uint32_t> vectors;
    std::map<std::size_t, Targets> calls;
    bool changed = false;

    static bool merge(State& into, const State& from);
    State invoke(std::size_t fn, const State& input);
    void expression(ExprId id, State& state);
    void statement(StmtId id, State& state, State& returns);
    bool compatible(std::size_t a, std::size_t b) const;
public:
    InterruptFlow(const Program& program, Analysis& result,
                  const std::unordered_map<std::string, std::size_t>& names)
        : p(program), analysis(result), functions(names) {}
    void run();
};