#pragma once
#include "ec/pipeline.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>

using namespace ec;
using namespace ec::emcu;
using std::string;
using std::to_string;
using U32 = std::uint32_t;
using U64 = std::uint64_t;

class Emitter
{
    const Program& p;
    const Analysis& analysis;
    const Layout& layout;
    const Target& target;
    std::unordered_map<string, std::size_t> functions;
    std::vector<std::string> functionNames;
    std::string currentFunctionName = "startup";
    std::vector<string> lines;
    std::size_t serial = 0, nextSymbol = 0;
    U64 instructions = 0;
    bool needAdd = false, needSub = false, needMul = false, needDiv = false;
    string exitLabel;
    ReturnType returnType;

    string label() { return "ecL_" + currentFunctionName + "_" + to_string(serial++); }
    string functionLabel(std::size_t i) const { return "ecFn_" + functionNames.at(i); }
    void mark(const string& name) { lines.push_back(name + ":"); }
    void emit(const string& instruction)
    {
        lines.push_back(instruction);
        ++instructions;
    }
    void imm(const string& reg, U32 value) { emit("lim " + reg + " " + to_string(value)); }
    void jump(const string& name) { emit("jmp " + name); }
    void push(const string& reg)
    {
        emit("jeq ecStackFault g29 g27");
        emit("sub g29 g29 g28");
        emit("psh " + reg);
    }
    void pop(const string& reg)
    {
        emit("pop " + reg);
        emit("sum g29 g29 g28");
    }

    const Expression& expr(ExprId id) const { return p.expressions.at(id.index); }
    const ExpressionInfo& info(ExprId id) const { return analysis.expressions.at(id.index); }
    ObjectType valueType(ExprId id) const { return info(id).type.value().asValue(); }
    Scalar type(ExprId id) const { return valueType(id).representation(); }
    void pointerOffset(const ObjectType& pointer, bool subtract);

    void convert(Scalar t);
    void slot(std::size_t index);
    void address(ExprId id);
    void load(Scalar t);
    void store(Scalar t);
    void emitData();
    void initString(std::size_t index, const StringInitializer& s);
    void init(const Declaration& d);
    void value(ExprId id);
    void unary(const Unary& u, const Location& where);
    void binary(const Binary& b, const Location& where);
    void compare(const string& op, bool unsignedOperands);
    void arguments(const Call& c, const Function& fn, std::size_t skip);
    void call(const Call& c, ExprId id);
    void statement(StmtId id);
    void function(std::size_t index);
    void helpers();
    void unsignedSum(bool subtract);
    void unsignedMultiply();
    void unsignedDivide();

public:
    Emitter(const Program& program, const Analysis& a, const Layout& l, const Target& t)
        : p(program), analysis(a), layout(l), target(t)
    {
    }
    Assembly run();
};
