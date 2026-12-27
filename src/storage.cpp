#include "ec/storage.hpp"

constexpr Size word = 4;
constexpr Size applicationBytes = 0x10000u - 0x1000u;

constexpr Size alignUp(Size offset, Size alignment)
{
    return (offset + alignment - 1) / alignment * alignment;
}

constexpr Size elementBytes(Scalar type)
{
    switch (type)
    {
    case Scalar::Char:
    case Scalar::Int8:
    case Scalar::UInt8:  return 1;
    case Scalar::Int16:
    case Scalar::UInt16: return 2;
    case Scalar::Int32:
    case Scalar::UInt32: return 4;
    }
    return 0;
}



void LayoutPlanner::place(const Variable& var, Kind kind)
{
    // Seguiamo l'ordine di SemanticAnalyzer::run e dei suoi statement.
    // Verifichiamo la dichiarazione, senza cercare per nome: due scope
    // distinti possono avere variabili omonime.
    const auto index = layout.objects.size();
    if (index >= analysis.symbols.size())
        throw Diagnostic{ var.where, "Missing symbol for '" + var.name + "'" };

    const auto& symbol = analysis.symbols[index];
    const auto& decl = symbol.declaration;
    if (decl.name != var.name || decl.type != var.type || decl.where.path != var.where.path ||
        decl.where.line != var.where.line || decl.where.column != var.where.column ||
        (symbol.scope == 0) != (kind == Kind::Global))
        throw Diagnostic{ var.where, "Symbol order mismatch at '" + var.name + "'" };

    const Size element = elementBytes(var.type.representation());
    const Size count = var.type.extent.value_or(1);
    if (!element || !count || element * count > std::numeric_limits<std::uint32_t>::max())
        throw Diagnostic{ var.where, "Invalid object size for '" + var.name + "'" };

    const Size alignment = kind == Kind::Parameter ? word : element;
    const Size bytes = kind == Kind::Parameter ? word : element * count;
    const Size offset = alignUp(cursor, alignment);
    const Size end = offset + bytes;

    // Limite necessario anche con un solo frame, senza codice o firmware.
    // I globali sono gia' compresi nel cursore durante la prima passata.
    if (end + layout.dataBytes > applicationBytes)
        throw Diagnostic{ var.where, "EMCU application RAM exceeded by '" + var.name + "'" };

    ec::emcu::Storage storage;
    storage.kind = kind;
    storage.bytes = static_cast<std::uint32_t>(bytes);
    storage.offset = static_cast<std::int32_t>(offset);
    storage.name = var.name;

    layout.objects.push_back(storage);
    cursor = end;
}

void LayoutPlanner::visit(StmtId id)
{
    const auto& node = program.statements.at(id.index).node;
    if (const auto* declaration = std::get_if<Declaration>(&node))
    {
        place(declaration->variable, Kind::Local);
        if (const auto& s = declaration->stringInitializer)
        {
            if (layout.initialData.size() + s->bytes.size() > applicationBytes)
                throw Diagnostic{s->where, "String templates exceed EMCU RAM"};
            layout.objects.back().templateOffset = static_cast<std::uint32_t>(layout.initialData.size());
            layout.initialData += s->bytes;
        }
    }
    else if (const auto* block = std::get_if<Block>(&node))
    {
        for (const auto child : block->statements) visit(child);
    }
    else if (const auto* branch = std::get_if<If>(&node))
    {
        visit(branch->thenBranch);
        if (branch->elseBranch) visit(*branch->elseBranch);
    }
    else if (const auto* loop = std::get_if<While>(&node))
        visit(loop->body);
    else if (const auto* forLoop = std::get_if<For>(&node))
    {
        if (forLoop->init) visit(*forLoop->init);
        visit(forLoop->body);
    }
    // Return ed ExpressionStatement non dichiarano oggetti.
}

Layout LayoutPlanner::run()
{
    layout.objects.reserve(analysis.symbols.size());
    layout.frameBytes.reserve(program.functions.size());

    for (const auto& global : program.globals)
        place(global.variable, Kind::Global);
    layout.dataBytes = static_cast<std::uint32_t>(alignUp(cursor, word));
    layout.initialData.resize(layout.dataBytes, 0);
    for (std::size_t i = 0; i < program.globals.size(); ++i)
    {
        if (const auto& bytes = program.globals[i].embeddedBytes)
            layout.initialData.replace(layout.objects[i].offset, bytes->size(), *bytes);
        else if (const auto& s = program.globals[i].stringInitializer)
            layout.initialData.replace(layout.objects[i].offset, s->bytes.size(), s->bytes);
    }

    for (const auto& fn : program.functions)
    {
        cursor = 0;
        for (const auto& param : fn.parameters) place(param, Kind::Parameter);
        visit(fn.body);
        layout.frameBytes.push_back(static_cast<std::uint32_t>(alignUp(cursor, word)));
    }

    if (layout.objects.size() != analysis.symbols.size())
        throw Diagnostic{ analysis.symbols.at(layout.objects.size()).declaration.where,
                         "Unexpected symbol after storage planning" };

    layout.dataBytes = static_cast<std::uint32_t>(alignUp(layout.initialData.size(), word));
    layout.initialData.resize(layout.dataBytes, 0);
    return std::move(layout);
}