#include "ec/semantic.hpp"

static std::size_t ivt_index_to_n_arguments(uint32_t index)
{
    //TODO : definire le interrupt in un header
    switch (index)
    {
        case 0: return 1;
        case 1: return 0;
        case 2: return 1;
        case 3: return 0;
    }

    return 0;
}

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
    InterruptFlow(_program, _analysis, _functions).run();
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
        if (fn.name == "__int" || fn.name == "__register_isr")
            fail(fn.where, "Reserved intrinsic name '" + fn.name + "'");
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
        if (!n || n > std::numeric_limits<std::uint32_t>::max() / scalarSize(var.type.representation()))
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
        if (!t.extent || t.pointerDepth || t.element != Scalar::Char)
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
    checkConversion(decl.variable.type, *decl.initializer);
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
        valueType(branch->condition);
        const bool thenNext = body(branch->thenBranch);
        const bool elseNext = !branch->elseBranch || body(*branch->elseBranch);
        return thenNext || elseNext;
    }
    else if (const auto* loop = std::get_if<While>(&s.node))
    {
        valueType(loop->condition);
        body(loop->body);
        return !alwaysTrue(loop->condition);
    }
    else if (const auto* loopFor = std::get_if<For>(&s.node))
    {
        enterScope();
        if (loopFor->init) statement(*loopFor->init);
        if (loopFor->condition) valueType(*loopFor->condition);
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
        if (ret->value) checkConversion(*_returnType, *ret->value);
        return false;
    }
    return true;
}

ExpressionInfo SemanticAnalyzer::expression(ExprId id)
{
    const auto info = infer(id);
    _analysis.expressions.at(id.index) = info;
    return info;
}

ObjectType SemanticAnalyzer::valueType(ExprId id)
{
    const auto info = expression(id);
    if (!info.type) fail(expr(id).where, "Void expression used as a value");
    return info.type->asValue();
}

Scalar SemanticAnalyzer::requireScalar(ExprId id)
{
    const auto t = valueType(id);
    if (t.pointerDepth) fail(expr(id).where, "Expected integer, found pointer");
    return t.element;
}

bool SemanticAnalyzer::nullConstant(ExprId id) const
{
    const auto& e = expr(id);
    const auto* literal = std::get_if<Literal>(&e.node);
    return literal && !character(*literal) && number(*literal, e.where) == 0;
}

void SemanticAnalyzer::checkConversion(const ObjectType& target, ExprId source)
{
    const auto from = valueType(source);
    const auto to = target.asValue();
    if (!to.pointerDepth && !from.pointerDepth) return;
    if (to.pointerDepth && nullConstant(source)) return;
    if (to.pointerDepth != from.pointerDepth || to.element != from.element)
        fail(expr(source).where, "Incompatible pointer conversion, use an explicit cast");
    if (from.volatileMask & ~to.volatileMask)
        fail(expr(source).where, "Implicit conversion discards volatile");
    const auto immediate = std::uint64_t{1} << (to.pointerDepth - 1);
    if ((from.volatileMask ^ to.volatileMask) & ~immediate)
        fail(expr(source).where, "Incompatible nested pointer qualifiers");
}

ObjectType SemanticAnalyzer::requireTarget(ExprId id)
{
    const auto info = expression(id);
    if (!info.assignable || !info.type || info.type->extent)
        fail(expr(id).where, "Expected a modifiable scalar variable or array element");
    return *info.type;
}

ExpressionInfo SemanticAnalyzer::call(const Call& node, ExprId id)
{
    const auto& where = expr(id).where;
    if (lookup(node.function))
        fail(where, "Object '" + node.function + "' is not callable");
    if (node.function == "__register_isr")
    {
        expression(node.arguments.front());
        const auto& handler = expr(node.arguments[1]);
        const auto& name = std::get<Name>(handler.node).identifier;
        if (lookup(name)) fail(handler.where, "Object '" + name + "' is not callable");
        return {std::nullopt, std::nullopt, false};
    }
    if (node.function == "__int")
    {
        const auto vectorId = node.arguments.front();
        expression(vectorId);
        if (const auto& target = _analysis.isrFunction.at(id.index))
            return checkArguments(node, where, _program.functions.at(*target), 1);
        const auto& vector = expr(vectorId);
        const auto index = number(std::get<Literal>(vector.node), vector.where);
        // ABI di firmware.S. Il vettore non occupa uno slot sullo stack.
        const auto argc = node.arguments.size() - 1;
        if (index <= 3)
        {
            const std::size_t expected = ivt_index_to_n_arguments(index);
            if (argc != expected)
                fail(where, "INT " + std::to_string(index) + " expects " +
                     std::to_string(expected) + " payload argument(s)");

            if (index == 1) return scalar(Scalar::Char);   // getchar
            if (index == 3) return scalar(Scalar::UInt32); // <-- getticks

            const auto arg = node.arguments[1];
            if (index == 0) // printf
            {
                const auto t = valueType(arg);
                if (t.pointerDepth != 1 || t.element != Scalar::Char)
                    fail(expr(arg).where, "INT 0 expects a char array or char pointer");
            }
            else requireScalar(arg); // putchar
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
    return checkArguments(node, where, _program.functions.at(it->second), 0);
}

ExpressionInfo SemanticAnalyzer::checkArguments(const Call& node, const Location& where,
                                               const Function& fn, std::size_t skip)
{
    const auto argc = node.arguments.size() - skip;
    if (fn.parameters.size() != argc)
        fail(where, std::string(skip ? "ISR '" : "Function '") + fn.name + "' expects " +
             std::to_string(fn.parameters.size()) + " arguments, got " + std::to_string(argc));

    for (std::size_t i = 0; i < argc; ++i)
    {
        const auto arg = node.arguments[i + skip];
        const auto& parameter = fn.parameters[i].type;
        if (!parameter.extent)
            checkConversion(parameter, arg);
        else
        {
            const auto actual = expression(arg).type;
            if (!actual || *actual != parameter)
                fail(expr(arg).where, "Incompatible array for parameter '" +
                     fn.parameters[i].name + "' of '" + fn.name + "'");
        }
    }
    if (fn.result) return {fn.result->asValue(), std::nullopt, false};
    return {std::nullopt, std::nullopt, false};
}

ExpressionInfo SemanticAnalyzer::infer(ExprId id)
{
    const auto& e = expr(id);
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
        if (!array.type || !array.type->asValue().pointerDepth)
            fail(e.where, "Subscript requires an array or pointer");
        requireScalar(sub->index);
        const auto element = array.type->dereferenced();
        if (!array.type->extent) return {element, std::nullopt, true};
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
        return {element, array.symbol, true};
    }
    if (const auto* a = std::get_if<Assignment>(&e.node))
    {
        const auto target = requireTarget(a->target);
        checkConversion(target, a->value);
        return {target.asValue(), std::nullopt, false};
    }
    if (const auto* c = std::get_if<Cast>(&e.node))
    {
        valueType(c->operand);
        return {c->type.asValue(), std::nullopt, false};
    }
    if (const auto* u = std::get_if<Unary>(&e.node))
    {
        const auto& op = u->op;
        if (op == "++" || op == "--" || op == "post++" || op == "post--")
            return {requireTarget(u->operand).asValue(), std::nullopt, false};
        if (op == "&")
        {
            auto t = requireTarget(u->operand);
            if (t.pointerDepth >= 63) fail(e.where, "Too many pointer levels");
            ++t.pointerDepth;
            return {t, std::nullopt, false};
        }
        if (op == "*")
        {
            const auto t = valueType(u->operand);
            if (!t.pointerDepth) fail(e.where, "Cannot dereference an integer, cast to a pointer first");
            return {t.dereferenced(), std::nullopt, true};
        }
        if (op == "!") { valueType(u->operand); return scalar(Scalar::Int32); }
        const auto type = requireScalar(u->operand);
        if (op == "+" || op == "-" || op == "~") return scalar(promote(type));
        fail(e.where, "Unknown unary operator '" + op + "'");
    }
    if (const auto* b = std::get_if<Binary>(&e.node))
    {
        const auto left = valueType(b->lhs);
        const auto right = valueType(b->rhs);
        const auto& op = b->op;
        if (left.pointerDepth || right.pointerDepth)
        {
            if (op == "&&" || op == "||") return scalar(Scalar::Int32);
            if (left.pointerDepth && !right.pointerDepth && (op == "+" || op == "-"))
                return {left, std::nullopt, false};
            if (right.pointerDepth && !left.pointerDepth && op == "+")
                return {right, std::nullopt, false};
            const bool compatible = left.pointerDepth == right.pointerDepth &&
                                    left.element == right.element;
            if ((op == "==" || op == "!=") &&
                (compatible || nullConstant(b->lhs) || nullConstant(b->rhs)))
                return scalar(Scalar::Int32);
            if (compatible && (op == "-" || op == "<" || op == ">" || op == "<=" || op == ">="))
                return scalar(Scalar::Int32);
            fail(e.where, "Invalid pointer operands for '" + op + "'");
        }
        const auto lhs = left.element;
        const auto rhs = right.element;
        if (op == "<<" || op == ">>") return scalar(promote(lhs));
        if (op == "==" || op == "!=" || op == "<" || op == ">" ||
            op == "<=" || op == ">=" || op == "&&" || op == "||")
            return scalar(Scalar::Int32);
        if (op == "+" || op == "-" || op == "*" || op == "/" || op == "%" ||
            op == "&" || op == "|" || op == "^")
            return scalar(commonType(lhs, rhs));
        fail(e.where, "Unknown binary operator '" + op + "'");
    }
    return call(std::get<Call>(e.node), id);
}
// An external ISR is represented by p.functions.size(). Its POP convention
// differs from eC, even when the source-level parameter types coincide.
bool InterruptFlow::merge(State& into, const State& from)
{
    if (!from) return false;
    if (!into) { into = from; return true; }
    bool grew = false;
    for (const auto& [slot, targets] : *from)
    {
        auto& current = into->at(slot);
        const auto n = current.size();
        current.insert(targets.begin(), targets.end());
        if (current.size() != n) grew = true;
    }
    return grew;
}

bool InterruptFlow::compatible(std::size_t a, std::size_t b) const
{
    if (a == b) return true;
    if (a == p.functions.size() || b == p.functions.size()) return false;
    const auto& x = p.functions[a];
    const auto& y = p.functions[b];
    if (x.result != y.result || x.parameters.size() != y.parameters.size()) return false;
    for (std::size_t i = 0; i < x.parameters.size(); ++i)
    {
        const auto& t = x.parameters[i].type;
        const auto& u = y.parameters[i].type;
        if (t != u) return false;
    }
    return true;
}

void InterruptFlow::run()
{
    analysis.isrFunction.resize(p.expressions.size());
    Table initial;
    for (std::size_t i = 0; i < p.expressions.size(); ++i)
    {
        const auto& e = p.expressions[i];
        const auto* c = std::get_if<Call>(&e.node);
        if (!c || (c->function != "__int" && c->function != "__register_isr")) continue;
        const bool install = c->function == "__register_isr";
        if (install && c->arguments.size() != 2)
            fail(e.where, "__register_isr expects a vector and a function name");
        if (c->arguments.empty()) fail(e.where, "__int expects an interrupt vector");
        const auto& v = p.expressions.at(c->arguments[0].index);
        const auto* lit = std::get_if<Literal>(&v.node);
        if (!lit || character(*lit)) fail(v.where, "Expected integer literal for interrupt vector");
        const auto slot = number(*lit, v.where);
        if (slot > 255) fail(v.where, "Interrupt vector must be in [0, 255]");
        vectors[i] = slot;
        if (!install) continue;

        const auto& h = p.expressions.at(c->arguments[1].index);
        const auto* name = std::get_if<Name>(&h.node);
        if (!name) fail(h.where, "Expected ISR function name without parentheses");
        const auto it = functions.find(name->identifier);
        if (it == functions.end()) fail(h.where, "Unknown ISR '" + name->identifier + "'");
        analysis.isrFunction[i] = it->second;
        initial[slot] = {p.functions.size()};
    }
    if (initial.empty()) return;

    // Compute summaries until recursive calls and all branches stabilize.
    do
    {
        changed = false;
        State entry = initial;
        for (const auto& d : p.globals)
            if (d.initializer) expression(*d.initializer, entry);
        invoke(analysis.mainFunction, entry);
        for (auto& [context, output] : exits)
        {
            State state = context.second, returns;
            statement(p.functions.at(context.first).body, state, returns);
            merge(returns, state);
            if (merge(output, returns)) changed = true;
        }
    } while (changed);

    for (const auto& [id, targets] : calls)
    {
        const auto first = *targets.begin();
        for (auto t : targets)
            if (!compatible(first, t))
                fail(p.expressions[id].where, "INT " + std::to_string(vectors.at(id)) +
                     " may reach incompatible handlers or calling conventions");
        if (first != p.functions.size()) analysis.isrFunction[id] = first;
    }
}

InterruptFlow::State InterruptFlow::invoke(std::size_t fn, const State& input)
{
    if (!input || fn == p.functions.size()) return input;
    auto [it, fresh] = exits.try_emplace(Context{fn, *input});
    if (fresh) changed = true;
    return it->second;
}

void InterruptFlow::expression(ExprId id, State& state)
{
    if (!state) return;
    const auto& node = p.expressions.at(id.index).node;
    if (const auto* c = std::get_if<Call>(&node))
    {
        if (c->function == "__register_isr")
        {
            state->at(vectors.at(id.index)) = {analysis.isrFunction.at(id.index).value()};
            return;
        }
        for (auto arg : c->arguments) expression(arg, state);
        if (!state) return;
        if (c->function == "__int")
        {
            const auto it = state->find(vectors.at(id.index));
            if (it == state->end()) return;
            State after;
            for (auto target : it->second)
            {
                calls[id.index].insert(target);
                merge(after, invoke(target, state));
            }
            state = std::move(after);
        }
        else if (const auto it = functions.find(c->function); it != functions.end())
            state = invoke(it->second, state);
    }
    else if (const auto* cast = std::get_if<Cast>(&node)) expression(cast->operand, state);
    else if (const auto* u = std::get_if<Unary>(&node)) expression(u->operand, state);
    else if (const auto* b = std::get_if<Binary>(&node))
    {
        expression(b->lhs, state);
        if (b->op == "&&" || b->op == "||")
        {
            State rhs = state;
            expression(b->rhs, rhs);
            merge(state, rhs);
        }
        else expression(b->rhs, state);
    }
    else if (const auto* a = std::get_if<Assignment>(&node))
    {
        expression(a->target, state);
        expression(a->value, state);
    }
    else if (const auto* s = std::get_if<Subscript>(&node))
    {
        expression(s->array, state);
        expression(s->index, state);
    }
}

void InterruptFlow::statement(StmtId id, State& state, State& returns)
{
    if (!state) return;
    const auto& node = p.statements.at(id.index).node;
    if (const auto* d = std::get_if<Declaration>(&node))
    {
        if (d->initializer) expression(*d->initializer, state);
    }
    else if (const auto* e = std::get_if<ExpressionStatement>(&node))
        expression(e->expression, state);
    else if (const auto* b = std::get_if<Block>(&node))
    {
        for (auto child : b->statements) statement(child, state, returns);
    }
    else if (const auto* branch = std::get_if<If>(&node))
    {
        expression(branch->condition, state);
        State alternate = state;
        statement(branch->thenBranch, state, returns);
        if (branch->elseBranch) statement(*branch->elseBranch, alternate, returns);
        merge(state, alternate);
    }
    else if (const auto* ret = std::get_if<Return>(&node))
    {
        if (ret->value) expression(*ret->value, state);
        merge(returns, state);
        state.reset();
    }
    else
    {
        const auto* f = std::get_if<For>(&node);
        if (f && f->init) statement(*f->init, state, returns);
        const auto condition = f ? f->condition : std::optional<ExprId>{std::get<While>(node).condition};
        const auto body = f ? f->body : std::get<While>(node).body;
        State head = state;
        for (;;)
        {
            state = head;
            if (condition) expression(*condition, state);
            State next = state;
            statement(body, next, returns);
            if (f && f->step) expression(*f->step, next);
            if (!merge(head, next)) break;
        }
        if (!condition) state.reset();
    }
}
