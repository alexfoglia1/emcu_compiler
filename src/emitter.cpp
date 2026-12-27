#include "ec/emitter.hpp"

constexpr U32 ramEnd = 0x04010000, appBase = 0x1000, instructionBytes = 13;

[[noreturn]] void error(const Location& location, const string& message)
{
    throw Diagnostic{location, message};
}

unsigned width(Scalar t)
{
    switch (t)
    {
    case Scalar::Int8: case Scalar::UInt8: case Scalar::Char: return 1;
    case Scalar::Int16: case Scalar::UInt16: return 2;
    default: return 4;
    }
}

U32 literalValue(const string& spelling, const Location& where)
{
    std::string_view s = spelling;
    if (!s.empty() && s.front() == '\'')
    {
        if (s.size() == 3) return static_cast<unsigned char>(s[1]);
        if (s.size() == 4 && s[1] == '\\')
        {
            switch (s[2])
            {
            case '0': return 0;
            case 'a': return 7;
            case 'b': return 8;
            case 't': return 9;
            case 'n': return 10;
            case 'v': return 11;
            case 'f': return 12;
            case 'r': return 13;
            case '\\': case '\'': case '"': case '?': return s[2];
            }
        }
        error(where, "Unsupported character literal " + spelling);
    }
    int base = 10;
    if (s.substr(0, 2) == "0x" || s.substr(0, 2) == "0X")
    {
        base = 16;
        s.remove_prefix(2);
    }
    U32 n{};
    const auto end = s.data() + s.size();
    const auto result = std::from_chars(s.data(), end, n, base);
    if (result.ec != std::errc{} || result.ptr != end)
        error(where, "Invalid integer literal '" + spelling + "'");
    return n;
}

// Keep every declaration in the byte-array group so the assembler
// preserves the exact order. Bound list length for std::regex.
void Emitter::emitData()
{
    lines.push_back(".data: base " + to_string(target.dataBase));

    const auto& data = layout.initialData;

    if (data.size() != layout.dataBytes)
        error(p.functions.at(analysis.mainFunction).where, "Inconsistent .data image");

    struct DataObject
    {
        std::size_t offset;
        std::size_t bytes;
        string name;
    };

    std::vector<DataObject> objects;

    for (const auto& obj : layout.objects)
    {
        if (obj.kind == Storage::Kind::Global)
            objects.push_back({ static_cast<std::size_t>(obj.offset), obj.bytes, obj.name });
        else if (obj.kind == Storage::Kind::Local && obj.templateOffset.has_value())
            objects.push_back({ *obj.templateOffset, obj.bytes, obj.name });
    }

    std::sort(objects.begin(), objects.end(), [](const DataObject& a, const DataObject& b)
        {
            return a.offset < b.offset;
        });

    std::size_t objectIndex = 0;

    for (std::size_t i = 0; i < data.size();)
    {
        while (objectIndex < objects.size() && i >= objects[objectIndex].offset + objects[objectIndex].bytes)
            ++objectIndex;

        const auto start = i;
        std::size_t end = data.size();
        string name = "padding";

        if (objectIndex < objects.size())
        {
            const auto& obj = objects[objectIndex];

            if (i >= obj.offset)
            {
                name = obj.name;
                end = std::min(data.size(), obj.offset + obj.bytes);
            }
            else
                end = obj.offset;
        }

        string line = ".ecData_" + name + "_" + to_string(start) + " byte [";

        if (!data[i])
        {
            while (i < end && !data[i]) ++i;
            line += to_string(i - start) + ":0";
        }
        else
        {
            do
            {
                if (i != start) line += ",";
                line += to_string(static_cast<unsigned char>(data[i++]));
            } while (i < end && i - start < 64);
        }

        lines.push_back(line + "]");
    }
}
Assembly Emitter::run()
{
    const auto& start = p.functions.at(analysis.mainFunction).where;
    if (layout.objects.size() != analysis.symbols.size() ||
        layout.frameBytes.size() != p.functions.size() ||
        analysis.expressions.size() != p.expressions.size())
        error(start, "Inconsistent program, analysis or layout");

    const U64 dataEnd = U64(target.dataBase) + layout.dataBytes;
    if (target.frameBase % 4 || target.frameBase <= appBase || target.frameBase > ramEnd - 4)
        error(start, "Invalid frameBase: align to 4 bytes and leave room for PSH RA");
    if (target.textBase < appBase || target.textBase >= target.frameBase)
        error(start, "Invalid textBase for EMCU");
    if (layout.dataBytes && (target.dataBase < appBase || target.dataBase % 4 ||
                             dataEnd > target.frameBase))
        error(start, "Invalid or unaligned .data section");

    for (std::size_t i = 0; i < p.functions.size(); ++i)
    {
        functions.emplace(p.functions[i].name, i);
        functionNames.push_back(p.functions[i].name);
    }

    if (layout.dataBytes) emitData();
    lines.push_back(".text: base " + to_string(target.textBase));
    imm("fp", target.frameBase);
    imm("g30", target.frameBase);
    imm("g29", (ramEnd - target.frameBase) / 4);
    imm("g28", 1);
    imm("g27", 0);
    imm("g26", 0x80000000u);
    const auto patch = lines.size();
    imm("g25", 0); // Risolto dopo il conteggio delle istruzioni.
    for (const auto& d : p.globals) init(d);
    emit("jal " + functionLabel(analysis.mainFunction));
    mark("ecDone");
    emit("jmp 0");

    for (std::size_t i = 0; i < p.functions.size(); ++i)
    {
        currentFunctionName = functionNames.at(i);
        function(i);
    }

    if (nextSymbol != layout.objects.size()) error(start, "Storage traversal mismatch");
    helpers();
    for (const string trap : {"ecStackFault", "ecIndexFault", "ecMathFault"})
    {
        mark(trap);
        jump(trap);
    }

    const U64 textEnd = target.textBase + instructions * instructionBytes;
    if (layout.dataBytes && target.textBase < dataEnd && target.dataBase < textEnd)
        error(start, "Generated .text overlaps .data (text size " +
                     to_string(instructions * instructionBytes) + " bytes)");
    const U64 imageEnd = layout.dataBytes ? std::max(textEnd, dataEnd) : textEnd;
    if (imageEnd > target.frameBase) error(start, "Program exceeds frameBase");
    for (std::size_t i = 0; i < layout.frameBytes.size(); ++i)
        if (imageEnd + layout.frameBytes[i] > target.frameBase)
            error(p.functions[i].where, "Frame does not fit above program image");
    lines[patch] = "lim g25 " + to_string(imageEnd);

    Assembly result;
    for (const auto& line : lines) result.source += line + "\n";
    return result;
}

// Estensione del segno senza shift aritmetico: (low ^ sign) - sign.
void Emitter::convert(Scalar t)
{
    if (width(t) == 4) return;
    const U32 sign = width(t) == 1 ? 128u : 32768u;
    imm("l4", 2 * sign - 1);
    emit("and l0 l0 l4");
    if (t == Scalar::Int8 || t == Scalar::Int16)
    {
        imm("l4", sign);
        emit("xor l0 l0 l4");
        emit("sub l0 l0 l4");
    }
}

void Emitter::slot(std::size_t index)
{
    const auto& object = layout.objects.at(index);
    if (object.kind == Storage::Kind::Global)
        imm("l2", target.dataBase + object.offset);
    else if (!object.offset)
        emit("mov l2 g30");
    else
    {
        imm("l2", static_cast<U32>(object.offset));
        emit("sum l2 g30 l2");
    }
}

// L1 = address, L0 = offset in elements. Wrap addresses modulo 2^32.
void Emitter::pointerOffset(const ObjectType& pointer, bool subtract)
{
    const auto stride = width(pointer.dereferenced().representation());
    if (stride != 1)
    {
        imm("l4", stride == 2 ? 1 : 2);
        emit("shl l0 l0 l4");
    }
    if (subtract) needSub = true;
    else needAdd = true;
    emit(subtract ? "jal ecUSub" : "jal ecUAdd");
}

// Compute an lvalue address in L2. Never read the destination here:
// some loads, including UART RX, have observable side effects.
void Emitter::address(ExprId id)
{
    const auto& e = expr(id);
    if (const auto* u = std::get_if<Unary>(&e.node); u && u->op == "*")
    {
        value(u->operand);
        emit("mov l2 l0");
        return;
    }
    if (const auto* sub = std::get_if<Subscript>(&e.node))
    {
        const auto& base = info(sub->array).type.value();
        if (!base.extent)
        {
            value(sub->array);
            push("l0");
            value(sub->index);
            pop("l1");
            pointerOffset(base, false);
            emit("mov l2 l0");
            return;
        }
        value(sub->index);
        imm("l4", *base.extent);
        emit("and l5 l0 g26");
        emit("jne ecIndexFault l5 g27");
        const auto valid = label();
        emit("jlt " + valid + " l0 l4");
        jump("ecIndexFault");
        mark(valid);
        if (width(base.representation()) != 1)
        {
            imm("l4", width(base.representation()));
            emit("mul l0 l0 l4");
        }
        address(sub->array);
        emit("sum l2 l2 l0");
        return;
    }
    const auto symbol = info(id).symbol.value();
    slot(symbol);
    if (info(id).type->extent && layout.objects.at(symbol).kind == Storage::Kind::Parameter)
        emit("lln l2 l2");
}

void Emitter::load(Scalar t)
{
    emit(width(t) == 1 ? "lby l0 l2" : width(t) == 2 ? "lwd l0 l2" : "lln l0 l2");
    if (t == Scalar::Int8 || t == Scalar::Int16) convert(t);
}

void Emitter::store(Scalar t)
{
    emit(width(t) == 1 ? "sby l2 l0" : width(t) == 2 ? "swd l2 l0" : "sln l2 l0");
}

void Emitter::initString(std::size_t index, const StringInitializer& s)
{
    const auto& object = layout.objects.at(index);
    if (object.kind == Storage::Kind::Global) return; // Already in the EELF.
    const auto size = static_cast<U32>(s.bytes.size());
    slot(index);
    imm("l1", target.dataBase + object.templateOffset.value());
    imm("l3", size);
    const auto copy = label();
    mark(copy);
    emit("lby l0 l1");
    emit("sby l2 l0");
    emit("sum l1 l1 g28");
    emit("sum l2 l2 g28");
    emit("sub l3 l3 g28");
    emit("jne " + copy + " l3 g27");
    if (object.bytes > size)
    {
        const auto clear = label();
        imm("l3", object.bytes - size);
        mark(clear);
        emit("sby l2 g27");
        emit("sum l2 l2 g28");
        emit("sub l3 l3 g28");
        emit("jne " + clear + " l3 g27");
    }
}

void Emitter::init(const Declaration& d)
{
    const auto index = nextSymbol++;
    if (d.stringInitializer) return initString(index, *d.stringInitializer);
    if (!d.initializer) return;
    value(*d.initializer);
    slot(index);
    store(d.variable.type.representation()); // SBY/SWD troncano al momento dello store.
}

void Emitter::function(std::size_t index)
{
    const auto& fn = p.functions.at(index);
    returnType = fn.result;
    exitLabel = label();
    mark(functionLabel(index));
    const auto bytes = layout.frameBytes.at(index);
    if (bytes)
    {
        imm("l4", bytes);
        emit("jlt ecStackFault g30 l4");
        emit("sub g30 g30 l4");
        emit("jlt ecStackFault g30 g25");
    }

    const auto paramBase = nextSymbol;
    nextSymbol += fn.parameters.size();
    for (auto j = fn.parameters.size(); j > 0; --j)
    {
        pop("l0");
        slot(paramBase + j - 1);
        emit("sln l2 l0");
    }
    push("ra");
    statement(fn.body);
    mark(exitLabel);
    pop("ra");
    if (bytes)
    {
        imm("l4", bytes);
        emit("sum g30 g30 l4");
    }
    emit("ret");
}

void Emitter::call(const Call& c, ExprId id)
{
    if (c.function == "__register_isr")
    {
        const auto& vector = expr(c.arguments.at(0));
        const auto index = literalValue(std::get<Literal>(vector.node).spelling, vector.where);
        emit("lim l0 IVT(" + to_string(index) + ")");
        emit("lim l1 " + functionLabel(analysis.isrFunction.at(id.index).value()));
        emit("sln l0 l1");
        return;
    }
    if (c.function == "__int")
    {
        // La fase semantica ha gia' validato il letterale e la firma.
        const auto& vector = expr(c.arguments.at(0));
        const auto index = literalValue(std::get<Literal>(vector.node).spelling, vector.where);
        if (const auto& targetFn = analysis.isrFunction.at(id.index))
        {
            // The eC prologue consumes the arguments and restores G29 itself.
            const auto& fn = p.functions.at(*targetFn);
            arguments(c, fn, 1);
            emit("int " + to_string(index));
            if (fn.result) emit("mov l0 g31");
            return;
        }
        for (std::size_t j = 1; j < c.arguments.size(); ++j)
        {
            value(c.arguments[j]); // scalare o indirizzo base del vettore
            push("l0");
        }
        // RA e' gia' salvato dal prologo. La ISR consuma gli argomenti con POP.
        emit("int " + to_string(index));

        if (const auto& result = info(id).type)
        {
            emit("mov l0 g31");
            convert(result->representation());
        }
        return;
    }

    const auto i = functions.at(c.function);
    const auto& fn = p.functions.at(i);
    arguments(c, fn, 0);
    emit("jal " + functionLabel(i));
    if (fn.result) emit("mov l0 g31");
}

void Emitter::arguments(const Call& c, const Function& fn, std::size_t skip)
{
    for (std::size_t j = 0; j < fn.parameters.size(); ++j)
    {
        value(c.arguments.at(j + skip));
        const auto& t = fn.parameters[j].type;
        if (!t.extent) convert(t.representation());
        push("l0");
    }
}

void Emitter::statement(StmtId id)
{
    const auto& node = p.statements.at(id.index).node;
    if (const auto* d = std::get_if<Declaration>(&node)) init(*d);
    else if (const auto* e = std::get_if<ExpressionStatement>(&node)) value(e->expression);
    else if (const auto* block = std::get_if<Block>(&node))
    {
        for (auto child : block->statements) statement(child);
    }
    else if (const auto* branch = std::get_if<If>(&node))
    {
        const auto alternate = label(), done = label();
        value(branch->condition);
        emit("jeq " + alternate + " l0 g27");
        statement(branch->thenBranch);
        if (branch->elseBranch) jump(done);
        mark(alternate);
        if (branch->elseBranch)
        {
            statement(*branch->elseBranch);
            mark(done);
        }
    }
    else if (const auto* w = std::get_if<While>(&node))
    {
        const auto top = label(), done = label();
        mark(top);
        value(w->condition);
        emit("jeq " + done + " l0 g27");
        statement(w->body);
        jump(top);
        mark(done);
    }
    else if (const auto* f = std::get_if<For>(&node))
    {
        const auto top = label(), done = label();
        if (f->init) statement(*f->init);
        mark(top);
        if (f->condition)
        {
            value(*f->condition);
            emit("jeq " + done + " l0 g27");
        }
        statement(f->body);
        if (f->step) value(*f->step);
        jump(top);
        mark(done);
    }
    else if (const auto* r = std::get_if<Return>(&node))
    {
        if (r->value)
        {
            value(*r->value);
            convert(returnType.value().representation());
            emit("mov g31 l0");
        }
        jump(exitLabel);
    }
}

void Emitter::value(ExprId id)
{
    const auto& e = expr(id);
    if (const auto* lit = std::get_if<Literal>(&e.node))
        imm("l0", literalValue(lit->spelling, e.where));
    else if (std::holds_alternative<Name>(e.node) || std::holds_alternative<Subscript>(e.node))
    {
        address(id);
        if (info(id).type.value().extent) emit("mov l0 l2");
        else load(type(id));
    }
    else if (const auto* cast = std::get_if<Cast>(&e.node))
    {
        value(cast->operand);
        convert(cast->type.representation());
    }
    else if (const auto* a = std::get_if<Assignment>(&e.node))
    {
        const bool indexed = !std::holds_alternative<Name>(expr(a->target).node);
        if (indexed)
        {
            address(a->target);
            push("l2");
        }
        value(a->value);
        convert(type(a->target));
        if (indexed) pop("l2");
        else address(a->target);
        store(type(a->target));
    }
    else if (const auto* u = std::get_if<Unary>(&e.node)) unary(*u, e.where);
    else if (const auto* b = std::get_if<Binary>(&e.node)) binary(*b, e.where);
    else call(std::get<Call>(e.node), id);
}

void Emitter::unary(const Unary& u, const Location& where)
{
    const auto& op = u.op;
    if (op == "&")
    {
        address(u.operand);
        emit("mov l0 l2");
        return;
    }
    if (op == "*")
    {
        value(u.operand);
        emit("mov l2 l0");
        load(valueType(u.operand).dereferenced().representation());
        return;
    }
    const auto t = type(u.operand);
    if (op == "++" || op == "--" || op == "post++" || op == "post--")
    {
        const bool postfix = op.size() > 2;
        const bool inc = op.back() == '+';
        address(u.operand);
        load(t);
        if (postfix) emit("mov l3 l0");
        if (t == Scalar::UInt32)
        {
            emit("mov l1 l0");
            const auto operand = valueType(u.operand);
            if (operand.pointerDepth)
                imm("l0", width(operand.dereferenced().representation()));
            else emit("mov l0 g28");
            if (inc) needAdd = true;
            else needSub = true;
            emit(inc ? "jal ecUAdd" : "jal ecUSub");
        }
        else emit(inc ? "sum l0 l0 g28" : "sub l0 l0 g28");
        convert(t);
        store(t);
        if (postfix) emit("mov l0 l3");
        return;
    }
    value(u.operand);
    if (op == "+") return;
    if (op == "~") emit("not l0 l0");
    else if (op == "!")
    {
        emit("mov l1 g27");
        compare("==", false);
    }
    else if (op == "-")
    {
        if (t == Scalar::UInt32)
        {
            needSub = true;
            emit("mov l1 g27");
            emit("jal ecUSub");
        }
        else emit("sub l0 g27 l0");
    }
    else error(where, "Unsupported unary operator " + op);
}

// Con segni diversi decidiamo dal bit 31. Con segni uguali JLT/JGT
// hanno lo stesso risultato sia per confronti signed che unsigned.
void Emitter::compare(const string& op, bool unsignedOperands)
{
    const auto yes = label(), no = label(), done = label();
    if (op == "==" || op == "!=")
        emit(string(op == "==" ? "jeq " : "jne ") + yes + " l1 l0");
    else
    {
        const auto same = label();
        const bool less = op.front() == '<';
        emit("xor l4 l1 l0");
        emit("and l4 l4 g26");
        emit("jeq " + same + " l4 g27");
        emit("and l4 l1 g26");
        emit(string(less != unsignedOperands ? "jne " : "jeq ") + yes + " l4 g27");
        jump(no);
        mark(same);
        if (op.size() == 2) emit("jeq " + yes + " l1 l0");
        emit(string(less ? "jlt " : "jgt ") + yes + " l1 l0");
    }
    mark(no);
    emit("mov l0 g27");
    jump(done);
    mark(yes);
    emit("mov l0 g28");
    mark(done);
}

void Emitter::binary(const Binary& b, const Location& where)
{
    const auto& op = b.op;
    value(b.lhs);
    if (op == "&&" || op == "||")
    {
        // Cortocircuito reale, anche in presenza di effetti collaterali.
        const auto stop = label(), done = label();
        const bool both = op == "&&";
        const string test = string(both ? "jeq " : "jne ") + stop + " l0 g27";
        emit(test);
        value(b.rhs);
        emit(test);
        emit(both ? "mov l0 g28" : "mov l0 g27");
        jump(done);
        mark(stop);
        emit(both ? "mov l0 g27" : "mov l0 g28");
        mark(done);
        return;
    }

    push("l0");
    value(b.rhs);
    pop("l1");
    const auto left = valueType(b.lhs);
    const auto right = valueType(b.rhs);
    if ((op == "+" || op == "-") && (left.pointerDepth || right.pointerDepth))
    {
        if (left.pointerDepth && right.pointerDepth)
        {
            needSub = true;
            emit("jal ecUSub");
            const auto stride = width(left.dereferenced().representation());
            if (stride != 1)
            {
                imm("l4", stride);
                emit("div l0 l0 l4");
            }
        }
        else
        {
            if (right.pointerDepth)
            {
                emit("mov l4 l0");
                emit("mov l0 l1");
                emit("mov l1 l4");
            }
            pointerOffset(left.pointerDepth ? left : right, op == "-");
        }
        return;
    }
    const bool u = type(b.lhs) == Scalar::UInt32 || type(b.rhs) == Scalar::UInt32;
    if (op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=")
        compare(op, u);
    else if (op == "&") emit("and l0 l1 l0");
    else if (op == "|") emit("orr l0 l1 l0");
    else if (op == "^") emit("xor l0 l1 l0");
    else if (op == "<<" || op == ">>")
    {
        imm("l4", 31);
        emit("and l5 l0 l4");
        emit("jne ecMathFault l5 l0");
        if (op == "<<") emit("shl l0 l1 l0");
        else if (type(b.lhs) == Scalar::UInt32) emit("shr l0 l1 l0");
        else
        {
            // SHR e' logico. Per x negativo: ~(~x >> n).
            imm("l4", 31);
            emit("shr l4 l1 l4");
            emit("sub l4 g27 l4");
            emit("xor l1 l1 l4");
            emit("shr l0 l1 l0");
            emit("xor l0 l0 l4");
        }
    }
    else if (op == "+")
    {
        if (u) { needAdd = true; emit("jal ecUAdd"); }
        else emit("sum l0 l1 l0");
    }
    else if (op == "-")
    {
        if (u) { needSub = true; emit("jal ecUSub"); }
        else emit("sub l0 l1 l0");
    }
    else if (op == "*")
    {
        if (u) { needMul = true; emit("jal ecUMul"); }
        else emit("mul l0 l1 l0");
    }
    else if (op == "/" || op == "%")
    {
        emit("jeq ecMathFault l0 g27");
        if (u)
        {
            needDiv = true;
            emit("jal ecUDiv");
            if (op == "%") emit("mov l0 l12");
        }
        else
        {
            // INT32_MIN / -1 non e' rappresentabile.
            const auto valid = label();
            emit("jne " + valid + " l1 g26");
            imm("l4", 0xffffffffu);
            emit("jeq ecMathFault l0 l4");
            mark(valid);
            if (op == "/") emit("div l0 l1 l0");
            else
            {
                emit("div l4 l1 l0");
                emit("mul l4 l4 l0");
                emit("sub l0 l1 l4");
            }
        }
    }
    else error(where, "Unsupported binary operator " + op);
}

// SUM/SUB controllano l'overflow signed anche quando il risultato richiesto
// e' unsigned. Due mezze parole permettono di ottenere il wrap modulo 2^32.
// L1 = a, L0 = b. Restituisce L0, preserva L2/L3 e i registri da L10 in su.
void Emitter::unsignedSum(bool subtract)
{
    imm("l4", 65535);
    imm("l5", 16);
    emit("and l6 l1 l4");
    emit("and l7 l0 l4");
    emit("shr l8 l1 l5");
    emit("shr l9 l0 l5");
    if (subtract)
    {
        emit("sub l6 l6 l7");
        emit("sub l8 l8 l9");
        imm("l7", 31);
        emit("shr l7 l6 l7");
        emit("sub l8 l8 l7");
    }
    else
    {
        emit("sum l6 l6 l7");
        emit("sum l8 l8 l9");
        emit("shr l7 l6 l5");
        emit("sum l8 l8 l7");
    }
    emit("and l6 l6 l4");
    emit("shl l8 l8 l5");
    emit("orr l0 l8 l6");
}

void Emitter::unsignedMultiply()
{
    mark("ecUMul");
    emit("mov l10 l1");
    emit("mov l11 l0");
    emit("mov l0 g27");
    mark("ecMulLoop");
    emit("jeq ecMulDone l11 g27");
    emit("and l12 l11 g28");
    emit("jeq ecMulSkip l12 g27");
    emit("mov l1 l10");
    unsignedSum(false);
    mark("ecMulSkip");
    emit("shl l10 l10 g28");
    emit("shr l11 l11 g28");
    jump("ecMulLoop");
    mark("ecMulDone");
    emit("ret");
}

void Emitter::unsignedDivide()
{
    // Divisione binaria MSB-first: quoziente L13, resto L12.
    mark("ecUDiv");
    emit("mov l10 l1");
    emit("mov l11 l0");
    emit("mov l12 g27");
    emit("mov l13 g27");
    imm("l14", 32);
    imm("l15", 31);
    mark("ecDivLoop");
    emit("shl l13 l13 g28");
    emit("shl l12 l12 g28");
    emit("shr l16 l10 l15");
    emit("orr l12 l12 l16");
    emit("shl l10 l10 g28");
    emit("xor l16 l12 l11");
    emit("and l16 l16 g26");
    emit("jeq ecDivSame l16 g27");
    emit("and l16 l12 g26");
    emit("jeq ecDivSkip l16 g27");
    jump("ecDivTake");
    mark("ecDivSame");
    emit("jlt ecDivSkip l12 l11");
    mark("ecDivTake");
    emit("mov l1 l12");
    emit("mov l0 l11");
    unsignedSum(true);
    emit("mov l12 l0");
    emit("orr l13 l13 g28");
    mark("ecDivSkip");
    emit("sub l14 l14 g28");
    emit("jne ecDivLoop l14 g27");
    emit("mov l0 l13");
    emit("ret");
}

void Emitter::helpers()
{
    if (needAdd) { mark("ecUAdd"); unsignedSum(false); emit("ret"); }
    if (needSub) { mark("ecUSub"); unsignedSum(true); emit("ret"); }
    if (needMul) unsignedMultiply();
    if (needDiv) unsignedDivide();
}