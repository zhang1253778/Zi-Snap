// Minimal no-op stubs replacing CLD2's HTML/stderr debug dumpers in production builds.
#include "debug.h"

namespace CLD2 {

void CLD2_Debug(const char*, int, int, bool, bool, const ScoringHitBuffer*, const ScoringContext*,
                const ChunkSpan*, const ChunkSummary*) {}

void CLD2_Debug2(const char*, bool, bool, const ScoringHitBuffer*, const ScoringContext*,
                 const SummaryBuffer*) {}

std::string GetPlainEscapedText(const std::string& txt) { return txt; }
std::string GetHtmlEscapedText(const std::string& txt) { return txt; }
std::string GetColorHtmlEscapedText(Language, const std::string& txt) { return txt; }
std::string GetLangColorHtmlEscapedText(Language, const std::string& txt) { return txt; }

void DumpResultChunkVector(FILE*, const char*, ResultChunkVector*) {}

} // namespace CLD2
