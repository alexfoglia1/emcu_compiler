#include "ec/semantic.hpp"


[[noreturn]] void fail(const Location& where, std::string message)
{
    throw Diagnostic{where, std::move(message)};
}

// Le conversioni sono implicite. Il backend deve applicare il tipo di
// destinazione a inizializzatori, assegnamenti, argomenti e return.
constexpr std::uint32_t scalarSize(Scalar type)
{
    switch (type)
    {
    case Scalar::Int8: case Scalar::UInt8: case Scalar::Char: return 1;
    case Scalar::Int16: case Scalar::UInt16: return 2;
    default: return 4;
    }
}

constexpr bool isSigned(Scalar type)
{
    return type == Scalar::Int8 || type == Scalar::Int16 || type == Scalar::Int32;
}

constexpr Scalar promote(Scalar type)
{
    return scalarSize(type) < 4 ? Scalar::Int32 : type;
}

constexpr Scalar commonType(Scalar lhs, Scalar rhs)
{
    return isSigned(promote(lhs)) && isSigned(promote(rhs)) ? Scalar::Int32 : Scalar::UInt32;
}

ExpressionInfo scalar(Scalar type)
{
    return {ObjectType{type, std::nullopt}, std::nullopt, false};
}

std::uint32_t number(const Literal& literal, const Location& where)
{
    std::string_view text = literal.spelling;
    int base = 10;
    if (text.substr(0, 2) == "0x" || text.substr(0, 2) == "0X")
    {
        base = 16;
        text.remove_prefix(2);
    }
    std::uint32_t value{};
    const auto end = text.data() + text.size();
    const auto [ptr, error] = std::from_chars(text.data(), end, value, base);
    if (error != std::errc{} || ptr != end)
        fail(where, "Invalid 32-bit integer literal '" + literal.spelling + "'");
    return value;
}

bool character(const Literal& literal)
{
    return !literal.spelling.empty() && literal.spelling.front() == '\'';
}

Analysis SemanticAnalyzer::run()
{
    _analysis.expressions.resize(_program.expressions.size());
    enterScope(); // 0 = globale
    registerFunctions();
    for (const auto& decl : _program.globals) declareVariable(decl.variable);
    validateEntryPoint();
    for (const auto& decl : _program.globals) initializer(decl);
    for (const auto& fn : _program.functions) function(fn);
    leaveScope();
    return std::move(_analysis);
}

void SemanticAnalyzer::registerFunctions()
{
    for (std::size_t i = 0; i < _program.functions.size(); ++i)
    {
        const auto& fn = _program.functions[i];
        if (fn.name == "__int")
            fail(fn.where, "Reserved intrinsic name '__int'");
        if (!_functions.emplace(fn.name, i).second)
            fail(fn.where, "Duplicate function '" + fn.name + "'");
    }
}

void SemanticAnalyzer::validateEntryPoint()
{
    const auto it = _functions.find("main");
    if (it == _functions.end())
    {
        Location where{{}, 1, 1};
        if (!_program.functions.empty()) where = _program.functions.front().where;
        else if (!_program.globals.empty()) where = _program.globals.front().variable.where;
        fail(where, "Missing entry point 'void main()'");
    }

    _analysis.mainFunction = it->second;
    const auto& fn = _program.functions[it->second];
    if (fn.result || !fn.parameters.empty())
        fail(fn.where, "Expected entry point 'void main()'");
}

void SemanticAnalyzer::declareVariable(const Variable& var)
{
    auto& scope = _scopes.back();
    if (scope.id == 0 && _functions.count(var.name))
        fail(var.where, "Global variable conflicts with function '" + var.name + "'");
    if (!scope.names.emplace(var.name, _analysis.symbols.size()).second)
        fail(var.where, "Duplicate declaration of '" + var.name + "'");

    if (var.type.extent)
    {
        const auto n = *var.type.extent;
        if (!n || n > std::numeric_limits<std::uint32_t>::max() / scalarSize(var.type.element))
            fail(var.where, "Invalid array byte size for '" + var.name + "'");
    }
    _analysis.symbols.push_back({var, scope.id});
}

std::optional<std::size_t> SemanticAnalyzer::lookup(const std::string& name) const
{
    for (auto scope = _scopes.rbegin(); scope != _scopes.rend(); ++scope)
        if (auto it = scope->names.find(name); it != scope->names.end())
            return it->second;
    return std::nullopt;
}

void SemanticAnalyzer::initializer(const Declaration& decl)
{
    if (decl.stringInitializer)
    {
        const auto& s = *decl.stringInitializer;
        const auto& t = decl.variable.type;
        if (!t.extent || t.element != Scalar::Char)
            fail(s.where, "String initializer requires a char array");
        if (s.bytes.size() > *t.extent)
            fail(s.where, "String initializer for '" + decl.variable.name +
                 "' needs " + std::to_string(s.bytes.size()) +
                 " bytes including NUL, capacity is " + std::to_string(*t.extent));
        return;
    }
    if (!decl.initializer) return;
    if (decl.variable.type.extent)
        fail(decl.variable.where, "Array initializers are not supported");
    requireScalar(*decl.initializer);
}

void SemanticAnalyzer::function(const Function& fn)
{
    enterScope();
    _returnType = fn.result;
    for (const auto& parameter : fn.parameters) declareVariable(parameter);

    // Parametri e dichiarazioni al primo livello condividono lo scope.
    const auto& outer = std::get<Block>(_program.statements.at(fn.body.index).node);
    if (block(outer) && fn.result)
        fail(fn.where, "Control reaches end of non-void function '" + fn.name + "'");
    leaveScope();
}

bool SemanticAnalyzer::block(const Block& node)
{
    bool fallsThrough = true;
    for (auto id : node.statements)
    {
        // Anche il codice irraggiungibile deve avere tipi e simboli validi.
        const bool next = statement(id);
        fallsThrough = fallsThrough && next;
    }
    return fallsThrough;
}

bool SemanticAnalyzer::body(StmtId id)
{
    if (std::holds_alternative<Block>(_program.statements.at(id.index).node))
        return statement(id);
    enterScope();
    const bool next = statement(id);
    leaveScope();
    return next;
}

bool SemanticAnalyzer::alwaysTrue(ExprId id) const
{
    const auto& e = expr(id);
    const auto* literal = std::get_if<Literal>(&e.node);
    return literal && !character(*literal) && number(*literal, e.where) != 0;
}

bool SemanticAnalyzer::statement(StmtId id)
{
    const auto& s = _program.statements.at(id.index);
    if (const auto* d = std::get_if<Declaration>(&s.node))
    {
        declareVariable(d->variable);
        initializer(*d);
    }
    else if (const auto* e = std::get_if<ExpressionStatement>(&s.node))
        expression(e->expression);
    else if (const auto* b = std::get_if<Block>(&s.node))
    {
        enterScope();
        const bool next = block(*b);
        leaveScope();
        return next;
    }
    else if (const auto* branch = std::get_if<If>(&s.node))
    {
        requireScalar(branch->condition);
        const bool thenNext = body(branch->thenBranch);
        const bool elseNext = !branch->elseBranch || body(*branch->elseBranch);
        return thenNext || elseNext;
    }
    else if (const auto* loop = std::get_if<While>(&s.node))
    {
        requireScalar(loop->condition);
        body(loop->body);
        return !alwaysTrue(loop->condition);
    }
    else if (const auto* loopFor = std::get_if<For>(&s.node))
    {
        enterScope();
        if (loopFor->init) statement(*loopFor->init);
        if (loopFor->condition) requireScalar(*loopFor->condition);
        if (loopFor->step) expression(*loopFor->step);
        body(loopFor->body);
        leaveScope();
        // La grammatica attuale non prevede break.
        return loopFor->condition && !alwaysTrue(*loopFor->condition);
    }
    else if (const auto* ret = std::get_if<Return>(&s.node))
    {
        if (_returnType && !ret->value) fail(s.where, "Expected a return value");
        if (!_returnType && ret->value) fail(s.where, "Void function cannot return a value");
        if (ret->value) requireScalar(*ret->value);
        return false;
    }
    return true;
}

ExpressionInfo SemanticAnalyzer::expression(ExprId id)
{
    const auto info = infer(expr(id));
    _analysis.expressions.at(id.index) = info;
    return info;
}

Scalar SemanticAnalyzer::requireScalar(ExprId id)
{
    const auto info = expression(id);
    if (!info.type) fail(expr(id).where, "Void expression used as a value");
    if (info.type->extent) fail(expr(id).where, "Expected scalar, found array");
    return info.type->element;
}

Scalar SemanticAnalyzer::requireTarget(ExprId id)
{
    const auto info = expression(id);
    if (!info.assignable || !info.type || info.type->extent)
        fail(expr(id).where, "Expected a modifiable scalar variable or array element");
    return info.type->element;
}

ExpressionInfo SemanticAnalyzer::call(const Call& node, const Location& where)
{
    if (lookup(node.function))
        fail(where, "Object '" + node.function + "' is not callable");
    if (node.function == "__int")
    {
        if (node.arguments.empty())
            fail(where, "__int expects an interrupt vector");

        const auto id = node.arguments.front();
        const auto& vector = expr(id);
        const auto* literal = std::get_if<Literal>(&vector.node);
        if (!literal || character(*literal))
            fail(vector.where, "Expected integer literal for interrupt vector");
        const auto index = number(*literal, vector.where);
        if (index > 255)
            fail(vector.where, "Interrupt vector must be in [0, 255]");
        expression(id);

        // ABI di firmware.S. Il vettore non occupa uno slot sullo stack.
        const auto argc = node.arguments.size() - 1;
        if (index <= 3)
        {
            const std::size_t expected = index == 1 ? 0 : 1;
            if (argc != expected)
                fail(where, "INT " + std::to_string(index) + " expects " +
                     std::to_string(expected) + " payload argument(s)");
            if (index == 1) return scalar(Scalar::Char); // getchar
            const auto arg = node.arguments[1];
            if (index == 0) // printf
            {
                const auto t = expression(arg).type;
                if (!t || !t->extent || t->element != Scalar::Char)
                    fail(expr(arg).where, "INT 0 expects a char array");
            }
            else requireScalar(arg); // print_two, putchar
            return {std::nullopt, std::nullopt, false};
        }

        // ISR personalizzate. Lo sviluppatore garantisce la firma e il bilanciamento.
        for (std::size_t j = 1; j < node.arguments.size(); ++j)
        {
            const auto arg = node.arguments[j];
            if (!expression(arg).type)
                fail(expr(arg).where, "Void argument to __int");
        }
        return scalar(Scalar::UInt32);
    }

    const auto it = _functions.find(node.function);
    if (it == _functions.end()) fail(where, "Unknown function '" + node.function + "'");
    const auto& fn = _program.functions[it->second];
    if (fn.parameters.size() != node.arguments.size())
        fail(where, "Function '" + node.function + "' expects " +
             std::to_string(fn.parameters.size()) + " arguments, got " +
             std::to_string(node.arguments.size()));

    for (std::size_t i = 0; i < node.arguments.size(); ++i)
    {
        const auto arg = node.arguments[i];
        const auto& parameter = fn.parameters[i].type;
        if (!parameter.extent)
            requireScalar(arg);
        else
        {
            const auto actual = expression(arg).type;
            if (!actual || actual->extent != parameter.extent || actual->element != parameter.element)
                fail(expr(arg).where, "Incompatible array for parameter '" +
                     fn.parameters[i].name + "' of '" + fn.name + "'");
        }
    }
    if (fn.result) return scalar(*fn.result);
    return {std::nullopt, std::nullopt, false};
}

ExpressionInfo SemanticAnalyzer::infer(const Expression& e)
{
    if (const auto* lit = std::get_if<Literal>(&e.node))
    {
        if (character(*lit)) return scalar(Scalar::Char);
        const auto n = number(*lit, e.where);
        return scalar(n <= 0x7fffffffu ? Scalar::Int32 : Scalar::UInt32);
    }
    if (const auto* name = std::get_if<Name>(&e.node))
    {
        const auto index = lookup(name->identifier);
        if (!index) fail(e.where, "Undeclared variable '" + name->identifier + "'");
        const auto type = _analysis.symbols[*index].declaration.type;
        return {type, index, !type.extent};
    }
    if (const auto* sub = std::get_if<Subscript>(&e.node))
    {
        const auto array = expression(sub->array);
        if (!array.type || !array.type->extent) fail(e.where, "Subscript requires an array");
        requireScalar(sub->index);
        const auto& index = expr(sub->index);
        if (const auto* lit = std::get_if<Literal>(&index.node))
        {
            if (!character(*lit) && number(*lit, index.where) >= *array.type->extent)
                fail(index.where, "Array index out of bounds");
        }
        else if (const auto* u = std::get_if<Unary>(&index.node); u && u->op == "-")
        {
            const auto& operand = expr(u->operand);
            const auto* magnitude = std::get_if<Literal>(&operand.node);
            if (magnitude && !character(*magnitude))
            {
                const auto n = number(*magnitude, operand.where);
                if (n != 0 && (n <= 0x7fffffffu || (0u - n) >= *array.type->extent))
                    fail(index.where, "Array index out of bounds");
            }
        }
        return {ObjectType{array.type->element, std::nullopt}, array.symbol, true};
    }
    if (const auto* a = std::get_if<Assignment>(&e.node))
    {
        const auto target = requireTarget(a->target);
        requireScalar(a->value);
        return scalar(target);
    }
    if (const auto* u = std::get_if<Unary>(&e.node))
    {
        const auto& op = u->op;
        if (op == "++" || op == "--" || op == "post++" || op == "post--")
            return scalar(requireTarget(u->operand));
        const auto type = requireScalar(u->operand);
        if (op == "!") return scalar(Scalar::Int32);
        if (op == "+" || op == "-" || op == "~") return scalar(promote(type));
        fail(e.where, "Unknown unary operator '" + op + "'");
    }
    if (const auto* b = std::get_if<Binary>(&e.node))
    {
        const auto lhs = requireScalar(b->lhs);
        const auto rhs = requireScalar(b->rhs);
        const auto& op = b->op;
        if (op == "<<" || op == ">>") return scalar(promote(lhs));
        if (op == "==" || op == "!=" || op == "<" || op == ">" ||
            op == "<=" || op == ">=" || op == "&&" || op == "||")
            return scalar(Scalar::Int32);
        if (op == "+" || op == "-" || op == "*" || op == "/" || op == "%" ||
            op == "&" || op == "|" || op == "^")
            return scalar(commonType(lhs, rhs));
        fail(e.where, "Unknown binary operator '" + op + "'");
    }
    return call(std::get<Call>(e.node), e.where);
}