#include <cstdio>
#include <cstdlib>
#include <string_view>

int main(int argc, char** argv)
{
    if (argc == 2 && std::string_view(argv[1]) == "--list-langs") {
        if (const auto* language = std::getenv("ZISNAP_TEST_OCR_LANGUAGE"); language && *language) {
            std::printf("List of available languages (1):\n%s\n", language);
        } else {
            std::puts("List of available languages (0):");
        }
        return 0;
    }
    const bool probe = argc == 4 && std::string_view(argv[1]) == "--print-parameters";
    const int languageOption = probe ? 2 : 3;
    if ((probe || argc == 5) && std::string_view(argv[languageOption]) == "-l") {
        const std::string_view language = argv[languageOption + 1];
        if (language == "fra") {
            std::puts(probe ? "Tesseract parameters:" : "texte reconnu");
            return 0;
        }
        if (language == "eng") std::fputs("Error opening data file eng.traineddata\n", stderr);
    }
    return 1;
}
