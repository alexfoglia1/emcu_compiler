#include "ec/pipeline.hpp"

#include <cstdlib>
#include <charconv>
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

static int help(const std::string& executable, int status)
{
    std::cout << "Usage: " << executable << " [options] <source.S>\n"
        << "EMCU Assembler\n\nOptions:\n"
        << "  -h, --help               Displays this help.\n"
        << "  --help-all               Displays all options.\n"
        << "  -v, --version            Displays version information.\n"
        << "  -o, --output <filename>  Output S file.\n"
        << "  -t, --text-base <address>  Address of text base.\n"
        << "  -d, --data-base <address>  Address of data base.\n"
        << "  -f, --frame-base <address> Address of frame base.\n"
        << "\nArguments:\n  source     eC source file.\n";
    return status;
}

static std::uint32_t toAddress(const std::string& address, std::uint32_t default_value)
{
    if (address.empty())
        return default_value;

    const bool hex = address.back() == 'h' || address.back() == 'H';

    const char* begin = address.data();
    const char* end = begin + address.size() - (hex ? 1 : 0);

    std::uint32_t value = 0;
    const auto [ptr, ec] = std::from_chars(begin, end, value, hex ? 16 : 10);

    if (ec != std::errc{} || ptr != end)
    {
        std::cout << "Invalid address value " << address << std::endl;
        return default_value;
    }
    return value;
}


int main(int argc, char* argv[])
{
    std::vector<std::string> args;
    std::string outputFile = "output.S";
    std::string textBase =  "10000h";
    std::string dataBase =  "30000h";
    std::string frameBase = "40000h";

    bool positional = false;

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        std::cout << "arg: " << arg << std::endl;
        if (positional || arg.empty() || arg[0] != '-' || arg == "-")
            args.push_back(arg);
        else if (arg == "--")
            positional = true;
        else if (arg == "-h" || arg == "--help" || arg == "--help-all" || arg == "-?")
            return help(argv[0], 0);
        else if (arg == "-v" || arg == "--version")
        {
            std::cout << "ecc 0.1.0\n";
            return 0;
        }
        else if (arg == "-o" || arg == "--output")
        {
            if (++i == argc)
            {
                std::cerr << "ecc: Missing value after '" << arg << "'.\n";
                return 1;
            }
            outputFile = argv[i];
        }
        else if (arg == "-f" || arg == "--frame-base")
        {
            if (++i == argc)
            {
                std::cerr << "ecc: Missing value after '" << arg << "'.\n";
                return 1;
            }
            frameBase = argv[i];
        }
        else if (arg == "-t" || arg == "--text-base")
        {
            if (++i == argc)
            {
                std::cerr << "ecc: Missing value after '" << arg << "'.\n";
                return 1;
            }
            textBase = argv[i];
        }
        else if (arg == "-d" || arg == "--data-base")
        {
            if (++i == argc)
            {
                std::cerr << "ecc: Missing value after '" << arg << "'.\n";
                return 1;
            }
            dataBase = argv[i];
        }
        else if (arg.rfind("--output=", 0) == 0)
            outputFile = arg.substr(9);
        else if (arg.rfind("-o", 0) == 0)
            outputFile = arg.substr(arg[2] == '=' ? 3 : 2);
        else if (arg.rfind("--text-base=", 0) == 0)
            textBase = arg.substr(12);
        else if (arg.rfind("-t", 0) == 0)
            textBase = arg.substr(arg[2] == '=' ? 3 : 2);
        else if (arg.rfind("--data-base=", 0) == 0)
            dataBase = arg.substr(12);
        else if (arg.rfind("-d", 0) == 0)
            dataBase = arg.substr(arg[2] == '=' ? 3 : 2);
        else if (arg.rfind("--frame-base=", 0) == 0)
            frameBase = arg.substr(13);
        else if (arg.rfind("-f", 0) == 0)
            frameBase = arg.substr(arg[2] == '=' ? 3 : 2);
        else
        {
            std::cerr << "emcu-asm: Unknown option '" << arg << "'.\n";
            return 1;
        }
    }

    if (args.size() != 1)
    {
        std::cerr << "Expected exactly one source file." << std::endl;
        return help(argv[0], 1);
    }

    std::uint32_t i_textBase = toAddress(textBase, 0x4000);
    std::uint32_t i_dataBase = toAddress(dataBase, 0xC000);
    std::uint32_t i_frameBase = toAddress(frameBase, 0xF000);

    const std::string sourceFile = args.at(0);
    std::cout << "Source:" << sourceFile << std::endl;
    std::cout << "Output:" << outputFile << std::endl;
    std::cout << "Text base: " << i_textBase << std::endl;
    std::cout << "Data base: " << i_dataBase << std::endl;
    std::cout << "Frame base: " << i_frameBase << std::endl;

    ec::SourceFile source{sourceFile, {}};
    std::ifstream input(sourceFile, std::ios::binary);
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
    std::cout << "\nParsing file " << sourceFile << " ...\n";

    std::cout << "Functions:   " << program.functions.size() << '\n';
    std::cout << "Globals:     " << program.globals.size() << '\n';
    std::cout << "Statements:  " << program.statements.size() << '\n';
    std::cout << "Expressions: " << program.expressions.size() << '\n';

    std::cout << "\nAnalyzing file " << sourceFile << " ...\n";
    auto res_sem = ec::analyze(program);

    if (!checkResult(res_sem))
        return EXIT_FAILURE;

    const auto& analysis = std::get<ec::Analysis>(res_sem);

    std::cout << "Successfull semantic analysis\n";
    std::cout << "Symbols: " << analysis.symbols.size() << '\n';
    std::cout << "Entry point: "
        << program.functions[analysis.mainFunction].name << '\n';

    std::cout << "\nPlanning memory layout ...\n";
    auto res_layout = ec::emcu::planStorage(program, analysis);

    if (!checkResult(res_layout))
        return EXIT_FAILURE;

    const auto& layout = std::get<ec::emcu::Layout>(res_layout);
    std::cout << "Successfull layout planning\n";

    std::cout << "Data size: " << layout.dataBytes << " bytes\n";

    for (std::size_t i = 0; i < program.functions.size(); ++i)
    {
        std::cout << "Frame " << program.functions[i].name
            << ": " << layout.frameBytes[i] << " bytes\n";
    }

    const ec::emcu::Target target{
        i_textBase,   // Text
        i_dataBase,   // Data
        i_frameBase   // Frame base
    };

    std::cout << "\nBuilding emcu asm source ...\n";

    auto emitted = ec::emcu::emitAssembly(program, analysis, layout, target);

    if (!checkResult(emitted))
        return EXIT_FAILURE;

    const auto& assembly = std::get<ec::emcu::Assembly>(emitted);

    std::ofstream output(outputFile);
    output << assembly.source;

    std::cout << "Generated " << outputFile << "\n";
}
