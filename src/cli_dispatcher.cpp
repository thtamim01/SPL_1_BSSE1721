#include "cli_dispatcher.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "rule_config.hpp"
#include "file_index.hpp"
#include "index_management.hpp"
#include "application.hpp"
#include "menu.hpp"
#include "scanner.hpp"
#include "duplicate_detector.hpp"
#include "quarantine.hpp"
#include "organization.hpp"
#include "protected_paths.hpp"
#include "version_store.hpp"
#include <cctype>
#include <charconv>
#include <istream>
#include <ostream>
#include <string>
#include <map>
#include <vector>

namespace folderflow
{
namespace
{
bool ordinaryInput(const fs::path& path, std::ostream& errors)
{
    std::error_code error;
    if (!isProtectedLocation(path, error) && !error)
        return true;
    errors << "The specified file is protected or its location could not be verified.\n";
    return false;
}

int runCommand(int argc, const char* const argv[], std::istream& consoleInput,
               std::ostream& consoleOutput, std::ostream& consoleErrors)
{
    const std::string command = argv[1];

    if (command == "--version-save" || command == "--version-list" ||
        command == "--version-show" || command == "--version-chunks" ||
        command == "--version-restore" || command == "--version-cleanup" ||
        command == "--snapshot-create" || command == "--snapshot-list" || command == "--snapshot-show")
        return runVersionCommand(argc, argv, consoleInput, consoleOutput, consoleErrors);

    if (command == "--quarantine" || command == "--restore-quarantine")
    {
        if (argc != 4 || *argv[2] == '\0' || *argv[3] == '\0')
        {
            consoleErrors << "Usage: folderflow " << command << " <folder> <file-or-id>\n";
            return 1;
        }
        consoleOutput << "Selected " << (command == "--quarantine" ? "file: " : "recovery ID: ")
                      << argv[3] << " in " << argv[2] << '\n'
                      << "Type YES to confirm " << command << ": " << std::flush;
        std::string answer;
        if (!std::getline(consoleInput, answer) || answer != "YES")
        {
            consoleOutput << "Cancelled.\n";
            return 0;
        }
        if (command == "--quarantine")
            return quarantineFile(fs::u8path(argv[2]), fs::u8path(argv[3]),
                                  consoleOutput, consoleErrors);
        return restoreQuarantine(fs::u8path(argv[2]), argv[3],
                                 consoleOutput, consoleErrors);
    }
    if (command == "--list-quarantine")
    {
        if (argc != 3 || *argv[2] == '\0')
        {
            consoleErrors << "Usage: folderflow --list-quarantine <folder>\n";
            return 1;
        }
        return listQuarantine(fs::u8path(argv[2]), consoleOutput, consoleErrors);
    }

    if (command == "--find-duplicates")
    {
        if (argc != 3 || *argv[2] == '\0')
        {
            consoleErrors << "Usage: folderflow --find-duplicates <folder>\n";
            return 1;
        }
        return runDuplicateDetection(fs::u8path(argv[2]), consoleOutput, consoleErrors);
    }

    if (command == "--scan")
    {
        if (argc == 2)
            return runApplication(consoleInput, consoleOutput);
        if (argc == 3 && *argv[2] != '\0')
            return runFolderScan(fs::u8path(argv[2]), consoleOutput, FileScanner{});
        consoleErrors << "Usage: folderflow --scan [folder]\n";
        return 1;
    }

    if (command == "--analyze-storage")
    {
        if (argc != 3 && argc != 4)
        {
            consoleErrors << "Usage: folderflow --analyze-storage <folder> [top-count]\n";
            return 1;
        }
        std::size_t limit = 5;
        if (argc == 4)
        {
            const std::string count = argv[3];
            const auto end = count.data() + count.size();
            const auto parsed = std::from_chars(count.data(), end, limit);
            if (parsed.ec != std::errc{} || parsed.ptr != end || limit < 1 || limit > 100)
            {
                consoleErrors << "Top count must be an integer from 1 to 100.\n";
                return 1;
            }
        }
        return runStorageAnalysis(fs::u8path(argv[2]), limit, consoleOutput, consoleErrors);
    }
    if (command == "--undo")
    {
        if (argc != 3)
        {
            consoleErrors << "Usage: folderflow --undo <folder>\n";
            return 1;
        }
        return undoOrganization(fs::u8path(argv[2]), consoleOutput, consoleErrors);
    }

    FileIndex index;
    if ((command == "--evaluate-rules" || command == "--dry-run" || command == "--organize") &&
    argc == 4)
    {
        const auto rulesPath = fs::u8path(argv[3]);
        if (!ordinaryInput(rulesPath, consoleErrors))
            return 1;
        const auto config = loadExtensionRules(rulesPath);
        if (!config.error.empty())
        {
            consoleErrors << config.error << '\n';
            return 1;
        }

        const auto scan = FileScanner{}.scan(fs::u8path(argv[2]));
        if (!scan.rootValid)
        {
            consoleErrors << "Invalid folder path.\n";
            return 1;
        }
        if (!scan.complete())
        {
            consoleErrors << "Scan incomplete. Rule evaluation stopped.\n";
            return 2;
        }

        struct DestinationGroup
        {
            std::string displayPath;
            std::vector<std::string> sources;
        };

        std::map<std::string, DestinationGroup> destinations;

        for (const auto& entry : scan.entries)
        {
            if (entry.kind != EntryKind::RegularFile)
                continue;

            std::string extension = entry.extension;
            for (char& ch : extension)
            {
                ch = static_cast<char>(
                    std::tolower(static_cast<unsigned char>(ch)));
            }

            const ExtensionRule* match = nullptr;
            for (const auto& rule : config.rules)
            {
                if (rule.extension == extension)
                {
                    match = &rule;
                    break;
                }
            }

            consoleOutput << entry.relativePath.generic_u8string();

            if (match)
            {
                const auto destination =
                    match->destination / entry.relativePath.filename();
                const std::string destinationPath =
                    destination.generic_u8string();

                std::string destinationKey = destinationPath;
                for (char& ch : destinationKey)
                {
                    if (ch >= 'A' && ch <= 'Z')
                        ch = static_cast<char>(ch - 'A' + 'a');
                }

                auto& group = destinations[destinationKey];
                if (group.sources.empty())
                    group.displayPath = destinationPath;

                group.sources.push_back(
                    entry.relativePath.generic_u8string());

#ifdef _WIN32
                if (command == "--dry-run")
                {
                    const auto parent = (scan.root / destination).parent_path();
                    const DWORD attributes = GetFileAttributesW(parent.c_str());
                    if (attributes != INVALID_FILE_ATTRIBUTES &&
                        (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    {
                        consoleOutput << " -> " << destinationPath
                                  << " [SKIP: destination folder is a junction or other reparse point]\n";
                        continue;
                    }
                }
#endif
                consoleOutput << " -> " << destinationPath;

                if (command == "--dry-run")
                {
                    std::error_code ec;
                    const bool occupied = fs::exists(scan.root / destination, ec);

                    if (ec)
                        consoleOutput << " [SKIP: cannot check destination]";
                    else if (occupied)
                        consoleOutput << " [SKIP: destination already exists]";
                    else
                        consoleOutput << " [DRY RUN: move proposed]";
                }

                consoleOutput << '\n';
            }
            else
            {
                consoleOutput << " -> no matching rule\n";
            }
        }

        for (const auto& [key, group] : destinations)
        {
            if (group.sources.size() < 2)
                continue;

            consoleOutput << "Conflict: " << group.displayPath << '\n';
            for (const auto& source : group.sources)
                consoleOutput << "  - " << source << '\n';
        }

        if (command == "--organize")
        {
            std::vector<OrganizationMove> moves;
            for (const auto& [key, group] : destinations)
                if (group.sources.size() == 1)
                    moves.push_back({fs::u8path(group.sources.front()), fs::u8path(group.displayPath)});
            return organizeFiles(scan.root, moves, consoleOutput, consoleErrors);
        }

        return 0;
    }
    if (command == "--check-rules" && argc == 3)
    {
         const auto rulesPath = fs::u8path(argv[2]);
         if (!ordinaryInput(rulesPath, consoleErrors))
            return 1;
         const auto result = loadExtensionRules(rulesPath);

        if (!result.error.empty())
         {
              consoleErrors << result.error << '\n';
              return 1;
         }

        for (const auto& rule : result.rules)
            consoleOutput << rule.extension << " -> "
                      << rule.destination.generic_u8string() << '\n';

        consoleOutput << "Loaded rules: " << result.rules.size() << '\n';
        return 0;
        }
    if ((command == "--save-index" || command == "--refresh-index" ||
         command == "--check-index") && argc == 4)
    {
        try
        {
            const auto folder = fs::u8path(argv[2]);
            const auto indexPath = fs::u8path(argv[3]);
            if (command == "--check-index")
                return ordinaryInput(indexPath, consoleErrors)
                    ? compareSavedIndex(folder, indexPath, consoleOutput, consoleErrors) : 1;
            return writeSavedIndex(folder, indexPath, command == "--refresh-index",
                                   consoleInput, consoleOutput, consoleErrors);
        }
        catch (const fs::filesystem_error&)
        {
            consoleErrors << "Could not resolve the folder or index path.\n";
            return 1;
        }
    }

    if (command == "--load-index" && argc == 3)
    {
        const auto indexPath = fs::u8path(argv[2]);
        if (!ordinaryInput(indexPath, consoleErrors))
            return 1;
        if (!index.loadFromFile(indexPath))
        {
            consoleErrors << "Could not load the index.\n";
            return 1;
        }

        consoleOutput << "Loaded " << index.size() << " file(s).\n";
        for (const auto& entry : index.allFiles())
            consoleOutput << entry.relativePath.generic_u8string() << '\n';

        return 0;
    }
    if ((command == "--find-name" || command == "--find-extension") && argc == 4)
    {
        const bool byExtension = command == "--find-extension";
        if (byExtension && *argv[3] == '\0')
        {
            consoleErrors << "Enter a file extension.\n";
            return 1;
        }
        try
        {
            const auto indexPath = fs::u8path(argv[2]);
            if (!ordinaryInput(indexPath, consoleErrors))
                return 1;
            if (!index.loadFromFile(indexPath))
            {
                consoleErrors << "Could not load the index.\n";
                return 1;
            }
        }
        catch (const fs::filesystem_error&)
        {
            consoleErrors << "Could not load the index.\n";
            return 1;
        }

        const auto matches = byExtension ? index.findByExtension(argv[3]) : index.findByName(argv[3]);
        for (const auto* file : matches)
        {
            consoleOutput << file->relativePath.generic_u8string() << '\n';
        }

        consoleOutput << "Matches: " << matches.size() << '\n';
        return 0;
    }
        if (command == "--index-summary" && argc == 3)
    {
        folderflow::FileIndex summaryIndex;
        const auto indexPath = fs::u8path(argv[2]);
        if (!ordinaryInput(indexPath, consoleErrors))
            return 1;
        if (!summaryIndex.loadFromFile(indexPath))
        {
            consoleErrors << "Could not load the index.\n";
            return 1;
        }

        consoleOutput << "Total files: " << summaryIndex.size() << '\n';
        return 0;
    }
    consoleErrors << "Usage:\n"
              << "  folderflow                  (interactive menu)\n"
              << "  folderflow --scan [folder]\n"
              << "  folderflow --analyze-storage <folder> [top-count]\n"
              << "  folderflow --find-duplicates <folder>\n"
              << "  folderflow --quarantine <folder> <relative-file>   (asks for YES)\n"
              << "  folderflow --list-quarantine <folder>\n"
              << "  folderflow --restore-quarantine <folder> <id>    (asks for YES)\n"
              << "  folderflow --save-index <folder> <index-file>\n"
              << "  folderflow --refresh-index <folder> <index-file>    (asks for YES)\n"
              << "  folderflow --load-index <index-file>\n"
              << "  folderflow --check-index <folder> <index-file>\n"
              << "  folderflow --find-name <index-file> <name-part>\n"
              << "  folderflow --find-extension <index-file> <extension>\n"
              << "  folderflow --index-summary <index-file>\n"
              << "  folderflow --check-rules <config-file>\n"
              << "  folderflow --version-save <root> <relative-file> (--new | --file-id <id>) [--metadata-only]\n"
              << "  folderflow --version-list <root> [--file-id <id> | --path <relative-file>]\n"
              << "  folderflow --version-show <root> <file-id> <version-number>\n"
              << "  folderflow --version-chunks <root>\n"
              << "  folderflow --version-restore <root> <file-id> <version-number> [--to <relative-file>]\n"
              << "  folderflow --version-cleanup <root> [--apply]\n"
              << "  folderflow --snapshot-create <root>\n"
              << "  folderflow --snapshot-list <root>\n"
              << "  folderflow --snapshot-show <root> <snapshot-id>\n"
              << "  folderflow --evaluate-rules <folder> <config-file>\n"
              << "  folderflow --dry-run <folder> <config-file>\n"
              << "  folderflow --organize <folder> <config-file>\n"
              << "  folderflow --undo <folder>\n";
    return 1;
}

}

int runCli(int argc, const char* const argv[], std::istream& consoleInput,
           std::ostream& consoleOutput, std::ostream& consoleErrors)
{
    if (argc > 1)
        return runCommand(argc, argv, consoleInput, consoleOutput, consoleErrors);

#ifdef _WIN32
    constexpr bool fileMovesAvailable = true;
#else
    constexpr bool fileMovesAvailable = false;
#endif

    return runMenu(consoleInput, consoleOutput,
        [&](const std::vector<std::string>& arguments)
        {
            std::vector<const char*> commandArgs{argv[0]};
            for (const auto& argument : arguments)
                commandArgs.push_back(argument.c_str());
            return runCommand(static_cast<int>(commandArgs.size()), commandArgs.data(),
                              consoleInput, consoleOutput, consoleErrors);
        }, fileMovesAvailable);
}
}
