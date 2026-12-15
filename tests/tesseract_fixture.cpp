#include <cstdio>
#include <cstdlib>
#include <string_view>

int main(int argc, char** argv)
{
    int offset = 1;
    std::string_view tessdataDir;
    if (argc >= 3 && std::string_view(argv[1]) == "--tessdata-dir") {
        tessdataDir = argv[2];
        offset = 3;
    }
    if (const auto* expected = std::getenv("ZISNAP_TEST_EXPECTED_TESSDATA"); expected && *expected) {
        if (tessdataDir != expected) return 1;
    }
    const int remaining = argc - offset;
    if (remaining == 1 && std::string_view(argv[offset]) == "--list-langs") {
        if (const auto* language = std::getenv("ZISNAP_TEST_OCR_LANGUAGE"); language && *language) {
            std::printf("List of available languages (1):\n%s\n", language);
        } else {
            std::puts("List of available languages (0):");
        }
        return 0;
    }
    const bool probe = remaining == 3 && std::string_view(argv[offset]) == "--print-parameters";
    const int languageOption = offset + (probe ? 1 : 2);
    if ((probe || remaining == 4) && std::string_view(argv[languageOption]) == "-l") {
        const std::string_view language = argv[languageOption + 1];
        if (language == "fra") {
            std::puts(probe ? "Tesseract parameters:" : "texte reconnu");
            return 0;
        }
        if (language == "eng") std::fputs("Error opening data file eng.traineddata\n", stderr);
    }
    return 1;
}
