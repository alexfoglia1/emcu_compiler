#include "ec/pipeline.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>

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

    if (auto* unit = std::get_if<ec::TranslationUnit>(&res_pp))
    {
        for (const auto& line : *unit)
        {
            std::cout << line.origin.line << " | " << line.text << std::endl;
        }

        auto res_lxr = ec::tokenize(*unit);

        if (auto* tokens = std::get_if<ec::Tokens>(&res_lxr))
        {
            auto res_prs = ec::parse(*tokens);
        }
    }

    // TODO: propagare le diagnostiche e fermarsi al primo stadio fallito.
    // 1. ec::preprocess(source)
    // 2. ec::tokenize(unit)
    // 3. ec::parse(tokens)
    // 4. ec::analyze(program)
    // 5. ec::emcu::planStorage(program, analysis)
    // 6. ec::emcu::emitAssembly(program, analysis, layout, target)
    // 7. Scrivere il sorgente .S solo dopo il completamento delle verifiche.
    std::cerr << "Compilazione eC non implementata. Nessun .S generato.\n";
    return 2;
}
