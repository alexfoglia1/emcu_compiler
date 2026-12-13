#include "ec/pipeline.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>

template<typename T>
bool checkResult(const ec::Result<T>& result)
{
    if (const auto* errors =
        std::get_if<std::vector<ec::Diagnostic>>(&result))
    {
        for (const auto& error : *errors)
        {
            std::cerr << error.where.path.string()
                << ":" << error.where.line
                << ":" << error.where.column
                << ": error: " << error.message
                << '\n';
        }

        return false;
    }

    return true;
}

int main(int argc, char* argv[])
{
    if (argc != 2) {
        std::cerr << "Usage: ecc sourcefile.ec\n";
        return EXIT_FAILURE;
    }

    ec::SourceFile source{argv[1], {}};
    std::ifstream input(source.path, std::ios::binary);
    if (!input) {
        std::cerr << "Cannot open " << source.path << '\n';
        return EXIT_FAILURE;
    }

    char buffer[8192];
    while (input.read(buffer, sizeof buffer) || input.gcount() > 0) {
        source.bytes.append(buffer, static_cast<std::size_t>(input.gcount()));
    }
    if (input.bad() || !input.eof()) {
        std::cerr << "Cannot read " << source.path << '\n';
        return EXIT_FAILURE;
    }

    std::cout << source.path << " is " << source.bytes.size() << " bytes long\n";

    auto res_pp = ec::preprocess(source);

    if (!checkResult(res_pp))
        return EXIT_FAILURE;

    const auto& unit = std::get<ec::TranslationUnit>(res_pp);

    auto res_lxr = ec::tokenize(unit);

    if (!checkResult(res_lxr))
        return EXIT_FAILURE;

    const auto& tokens = std::get<ec::Tokens>(res_lxr);

    auto res_prs = ec::parse(tokens);

    if (!checkResult(res_prs))
        return EXIT_FAILURE;

    const auto& program = std::get<ec::Program>(res_prs);

    std::cout << "Functions:   " << program.functions.size() << '\n';
    std::cout << "Globals:     " << program.globals.size() << '\n';
    std::cout << "Statements:  " << program.statements.size() << '\n';
    std::cout << "Expressions: " << program.expressions.size() << '\n';

    auto res_sem = ec::analyze(program);

    if (!checkResult(res_sem))
        return EXIT_FAILURE;

    const auto& analysis = std::get<ec::Analysis>(res_sem);

    std::cout << "Semantic analysis successful\n";
    std::cout << "Symbols: " << analysis.symbols.size() << '\n';
    std::cout << "Entry point: "
        << program.functions[analysis.mainFunction].name << '\n';

    std::cerr << "Compilazione eC non implementata. Nessun .S generato.\n";
    return 2;
}
