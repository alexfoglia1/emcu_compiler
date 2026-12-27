#pragma once

#include "ec/model.hpp"

namespace ec {

using Tokens = std::vector<Token>;

// 1. Espandere include e define, conservare le posizioni, diagnosticare
//    direttive sconosciute e inclusioni cicliche. Una sola unita' risultante.
Result<TranslationUnit> preprocess(const SourceFile& root);

// 2. Riconoscere commenti, parole chiave, tipi, letterali, operatori e
//    delimitatori. Aggiungere End e segnalare caratteri non riconosciuti.
Result<Tokens> tokenize(const TranslationUnit& unit);

// 3. Costruire l'AST. Separare dichiarazioni e funzioni, gestire i blocchi,
//    la precedenza degli operatori e l'associazione di else all'if piu' vicino.
Result<Program> parse(const Tokens& tokens);

struct Symbol {
    Variable declaration;
    std::size_t scope;
};

struct ExpressionInfo {
    std::optional<ObjectType> type; // Assente per chiamata void
    std::optional<std::size_t> symbol;
    bool assignable;
};

struct Analysis {
    // By ExprId. Registration target or representative eC signature for INT.
    // An empty slot uses the external firmware ABI.
    std::vector<std::optional<std::size_t>> isrFunction;
    std::size_t mainFunction; // Indice in Program::functions
    std::vector<Symbol> symbols;
    std::vector<ExpressionInfo> expressions; // Indicizzate da ExprId
};

// 4. Raccogliere le firme prima dei corpi. Richiedere esattamente un
//    void main() senza parametri. Risolvere gli scope, verificare tipi,
//    conversioni, indici, dimensioni, argomenti e valori di ritorno.
Result<Analysis> analyze(const Program& program);

namespace emcu {

struct Storage {
    enum class Kind { Global, Parameter, Local };
    Kind kind;
    std::int32_t offset; // Relativo alla base dati o al frame
    std::uint32_t bytes;
    std::optional<std::uint32_t> templateOffset{}; // Local string in .data
    std::string name;
};

struct Layout {
    std::vector<Storage> objects; // Stesso ordine di Analysis::symbols
    std::vector<std::uint32_t> frameBytes; // Ordine di Program::functions
    std::uint32_t dataBytes;
    std::string initialData; // Global objects and local string templates
};

// 5. Determinare occupazione dei vettori, allineamenti, posizioni dei
//    parametri, variabili locali, temporanei e salvataggio di RA.
Result<Layout> planStorage(const Program& program, const Analysis& analysis);

struct Target {
    std::uint32_t textBase;
    std::uint32_t dataBase;
    std::uint32_t frameBase;
};

struct Assembly {
    std::string source;
};

// 6. Emettere .data e .text, ingresso in main, uscita controllata,
//    label e salti, accessi tipizzati, chiamate e ritorni.
//    Verificare a emissione conclusa gli intervalli di testo e dati.
//    La risoluzione delle label e la produzione EELF spettano all'assembler.
Result<Assembly> emitAssembly(const Program& program, const Analysis& analysis,
                              const Layout& layout, const Target& target);

} // namespace emcu
} // namespace ec
