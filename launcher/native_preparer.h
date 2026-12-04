#pragma once

#include <filesystem>
#include <functional>
#include <string>

namespace ps4rt {

using PrepareLog = std::function<void(const std::wstring&)>;

// Converts decrypted SELF/ELF files (eboot.bin + libc.prx + libSceFios2.prx)
// into PS4RTB05 boot-linked.bin and offline AppContent profile content.bin.
void prepare_title(const std::filesystem::path& game,
                   const std::filesystem::path& output,
                   const PrepareLog& log);

std::string title_id_from_sfo(const std::filesystem::path& param_sfo);
std::string string_from_sfo(const std::filesystem::path& param_sfo, const std::string& field);

} // namespace ps4rt
