#include "../src/cli_dispatcher.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace
{
namespace fs = std::filesystem;

class Fixture
{
public:
    Fixture()
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto temp = fs::temp_directory_path();
        for (int attempt = 0; attempt < 20; ++attempt)
        {
            const auto candidate = temp / ("FolderFlow-dispatch-" + std::to_string(stamp) +
                                           "-" + std::to_string(attempt));
            if (fs::create_directory(candidate))
            {
                root = candidate;
                return;
            }
        }
        throw std::runtime_error("Could not create an owned test directory");
    }

    ~Fixture()
    {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }

    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    fs::path root;
};

void writeFile(const fs::path& path, const char* content)
{
    std::ofstream file(path, std::ios::binary);
    file << content;
    file.close();
    if (!file)
        throw std::runtime_error("Could not write a fixture file");
}

struct Result
{
    int status;
    std::string output;
    std::string errors;
};

Result run(std::initializer_list<std::string> arguments, std::istream& input)
{
    std::vector<const char*> argv{"folderflow"};
    for (const auto& argument : arguments)
        argv.push_back(argument.c_str());

    std::ostringstream output;
    std::ostringstream errors;
    const int status = folderflow::runCli(static_cast<int>(argv.size()), argv.data(),
                                          input, output, errors);
    return {status, output.str(), errors.str()};
}

Result run(std::initializer_list<std::string> arguments, const std::string& lines = "")
{
    std::istringstream input(lines);
    return run(arguments, input);
}

void check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

struct IndexFixture
{
    Fixture fixture;
    const fs::path folder = fixture.root / "files";
    const fs::path index = fixture.root / "saved index.txt";

    IndexFixture() { fs::create_directory(folder); }
};

std::string readFile(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    check(input.is_open(), "Could not read a fixture file");
    std::ostringstream bytes;
    bytes << input.rdbuf();
    check(!input.bad(), "Fixture read failed");
    return bytes.str();
}

bool hasTemporaryIndex(const fs::path& directory)
{
    for (const auto& entry : fs::directory_iterator(directory))
        if (entry.path().filename().generic_u8string().compare(0, 18, ".folderflow-index-") == 0)
            return true;
    return false;
}

#ifdef _WIN32
class ReadLock
{
public:
    ReadLock(const fs::path& path, DWORD sharing)
        : handle_(CreateFileW(path.c_str(), GENERIC_READ, sharing, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr))
    {
        check(handle_ != INVALID_HANDLE_VALUE, "Could not lock the disposable fixture");
    }
    ~ReadLock() { CloseHandle(handle_); }
    ReadLock(const ReadLock&) = delete;
    ReadLock& operator=(const ReadLock&) = delete;

private:
    HANDLE handle_;
};
#endif

void expectOutput(const Result& result, const char* expected)
{
    if (result.status != 0 || !result.errors.empty() ||
        result.output.find(expected) == std::string::npos)
        throw std::runtime_error(std::string("Expected output: ") + expected +
                                 "\nOutput: " + result.output + "\nErrors: " + result.errors);
}
}

int main()
{
    int passed = 0;
    int failed = 0;
    const auto test = [&](const char* name, auto body)
    {
        try
        {
            body();
            ++passed;
            std::cout << "PASS " << name << '\n';
        }
        catch (const std::exception& error)
        {
            ++failed;
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
        }
    };

    test("no arguments open the menu and 0 exits", []
    {
        const auto result = run({}, "0\n");
        expectOutput(result, "Choose a number:");
        expectOutput(result, "Goodbye.");
    });
    test("unknown command and invalid argument counts return usage errors", []
    {
        for (const auto& result : {run({"--unknown"}), run({"--dry-run", "."}),
                                  run({"--scan", ".", "."}), run({"--undo"})})
            check(result.status == 1 && result.output.empty() &&
                  result.errors.find("Usage:") == 0, "Expected usage on stderr");
    });
    test("scan supports the path argument and the existing prompt", []
    {
        Fixture fixture;
        writeFile(fixture.root / "report.pdf", "report");
        const auto folder = fixture.root.u8string();
        expectOutput(run({"--scan", folder}), "report.pdf");
        expectOutput(run({"--scan"}, folder + "\n"), "report.pdf");
    });
    test("menu scan and direct scan reach the same command", []
    {
        Fixture fixture;
        writeFile(fixture.root / "menu report.pdf", "report");
        const auto folder = fixture.root.u8string();
        const auto direct = run({"--scan", folder});
        expectOutput(direct, "menu report.pdf");
        const auto menu = run({}, "1\n" + folder + "\n0\n");
        expectOutput(menu, direct.output.c_str());
        expectOutput(menu, "Goodbye.");
    });
    test("storage analysis accepts a top count and rejects invalid counts", []
    {
        Fixture fixture;
        writeFile(fixture.root / "report.pdf", "report");
        const auto folder = fixture.root.u8string();
        expectOutput(run({"--analyze-storage", folder, "1"}), "report.pdf");
        const auto invalid = run({"--analyze-storage", folder, "1x"});
        check(invalid.status == 1 && invalid.output.empty() &&
              invalid.errors.find("Top count must be an integer") == 0,
              "Invalid top count should fail before analysis");
    });
    test("index commands save, load, compare, search and summarize", []
    {
        Fixture fixture;
        const auto folder = fixture.root / "files";
        fs::create_directory(folder);
        writeFile(folder / "report.pdf", "report");
        const auto root = folder.u8string();
        const auto index = (fixture.root / "saved.index").u8string();
        expectOutput(run({"--save-index", root, index}), "Saved 1 file(s).");
        expectOutput(run({"--load-index", index}), "report.pdf");
        expectOutput(run({"--check-index", root, index}), "Changed: 0, Missing: 0, Added: 0, Unchanged: 1");
        expectOutput(run({"--find-name", index, "report"}), "Matches: 1");
        expectOutput(run({"--index-summary", index}), "Total files: 1");
    });
    test("create is exclusive and rejects unsafe or internal destinations", []
    {
        IndexFixture fixture;
        writeFile(fixture.folder / "report.txt", "report");
        const auto folder = fixture.folder.u8string();
        const auto index = fixture.index.u8string();
        const auto occupied = fixture.fixture.root / "occupied.txt";
        writeFile(occupied, "keep this");
        check(run({"--save-index", folder, occupied.u8string()}).status == 1 &&
              readFile(occupied) == "keep this", "Create overwrote an existing file");
        const auto inside = fixture.folder / "new.index";
        const auto normalizedInside = fixture.folder / "." / "other.index";
        const auto missingParent = fixture.fixture.root / "missing" / "new.index";
        for (const auto& path : {inside, normalizedInside, missingParent, fixture.fixture.root})
            check(run({"--save-index", folder, path.u8string()}).status == 1,
                  "Create accepted an unsafe destination");
#ifdef _WIN32
        const auto caseAlias = fixture.fixture.root / "FILES" / "alias.index";
        for (const auto& bad : {caseAlias.u8string(), index + ":hidden", index + ".",
                               (fixture.fixture.root / "NUL.txt").u8string()})
            check(run({"--save-index", folder, bad}).status == 1, "Create accepted a Windows alias");
#endif
        const auto outside = fixture.folder / ".." / fixture.index.filename();
        expectOutput(run({"--save-index", folder, outside.u8string()}), "Saved 1 file(s).");
        expectOutput(run({"--load-index", index}), "report.txt");
        check(!fs::exists(inside) && !fs::exists(normalizedInside) &&
              !hasTemporaryIndex(fixture.fixture.root), "Create left an unexpected file");
    });
    test("refresh rejects arbitrary files and preserves an index on cancel", []
    {
        IndexFixture fixture;
        const auto folder = fixture.folder.u8string();
        const auto index = fixture.index.u8string();
        check(run({"--refresh-index", folder, index}, "YES\n").status == 1,
              "Refresh created a missing index");
        const char* invalid = "FOLDERFLOW_INDEX 1\nnot a valid record\n";
        writeFile(fixture.index, invalid);
        const auto refused = run({"--refresh-index", folder, index}, "YES\n");
        check(refused.status == 1 && refused.output.empty() && readFile(fixture.index) == invalid,
              "Refresh touched an invalid index");
        check(run({"--refresh-index", folder, fixture.fixture.root.u8string()}, "YES\n").status == 1,
              "Refresh accepted a directory");

        const auto validIndex = (fixture.fixture.root / "valid.index").u8string();
        expectOutput(run({"--save-index", folder, validIndex}), "Saved 0 file(s).");
        const auto validPath = fs::u8path(validIndex);
        const auto previous = readFile(validPath);
        writeFile(fixture.folder / "new.txt", "new");
        const auto cancelled = run({"--refresh-index", folder, validIndex}, "yes\n");
        expectOutput(cancelled, validPath.generic_u8string().c_str());
        expectOutput(cancelled, "Cancelled.");
        check(readFile(validPath) == previous && !hasTemporaryIndex(fixture.fixture.root),
              "Cancelled refresh changed the index");

        struct InterruptedConfirmation : std::streambuf
        {
            char token[3] = {'Y', 'E', 'S'};

            InterruptedConfirmation() { setg(token, token, token + 3); }
            int_type underflow() override { throw std::ios_base::failure("Confirmation read failed"); }
        } interrupted;
        std::istream input(&interrupted);
        const auto readFailure = run({"--refresh-index", folder, validIndex}, input);
        expectOutput(readFailure, "Cancelled.");
        check(input.bad() && readFile(validPath) == previous && !hasTemporaryIndex(fixture.fixture.root),
              "A failed confirmation read changed the index");

        expectOutput(run({"--refresh-index", folder, validIndex}, "YES\n"), "Refreshed 1 file(s).");
        expectOutput(run({"--load-index", validIndex}), "new.txt");
        check(!hasTemporaryIndex(fixture.fixture.root), "Successful refresh left a temporary file");
    });
    test("index comparison reports added, changed, missing and unchanged", []
    {
        IndexFixture fixture;
        const auto folder = fixture.folder.u8string();
        const auto index = fixture.index.u8string();
        writeFile(fixture.folder / "lost.txt", "lost");
        writeFile(fixture.folder / "changed.txt", "old");
        writeFile(fixture.folder / "same.txt", "same");
        expectOutput(run({"--save-index", folder, index}), "Saved 3 file(s).");
        expectOutput(run({"--check-index", folder, index}), "Changed: 0, Missing: 0, Added: 0, Unchanged: 3");

        fs::rename(fixture.folder / "lost.txt", fixture.fixture.root / "lost.txt");
        writeFile(fixture.folder / "changed.txt", "new size");
        writeFile(fixture.folder / "added.txt", "added");
        const auto diff = run({"--check-index", folder, index});
        expectOutput(diff, "[CHANGED] changed.txt\n[MISSING] lost.txt\n[ADDED] added.txt\n");
        expectOutput(diff, "Changed: 1, Missing: 1, Added: 1, Unchanged: 1");
    });
    test("extension search works through the CLI and rejects invalid indexes", []
    {
        IndexFixture fixture;
        writeFile(fixture.folder / "a.TXT", "one");
        writeFile(fixture.folder / "z.txt", "two");
        writeFile(fixture.folder / "b.log", "three");
        const auto index = fixture.index.u8string();
        check(run({"--find-extension", index, "TXT"}).status == 1, "Missing index accepted");
        expectOutput(run({"--save-index", fixture.folder.u8string(), index}), "Saved 3 file(s).");
        for (const char* query : {"txt", ".txt", "TXT", ".TXT"})
            expectOutput(run({"--find-extension", index, query}), "a.TXT\nz.txt\nMatches: 2");
        expectOutput(run({"--find-extension", index, ".absent"}), "Matches: 0");
        check(run({"--find-extension", index, ""}).status == 1, "Empty extension accepted");
        writeFile(fixture.index, "not an index");
        check(run({"--find-extension", index, "txt"}).status == 1, "Invalid index accepted");
    });
    test("menu creates, searches, compares and refreshes a saved index", []
    {
        IndexFixture fixture;
        writeFile(fixture.folder / "sample.txt", "original");
        const auto args = fixture.folder.u8string() + "\n" + fixture.index.u8string() + "\n";
        const auto search = "14\n" + fixture.index.u8string() + "\n.TXT\n";
        const auto created = run({}, "11\n" + args + search + "0\n");
        expectOutput(created, "Saved 1 file(s).");
        expectOutput(created, fixture.index.generic_u8string().c_str());
        expectOutput(created, "sample.txt\nMatches: 1");
        expectOutput(created, "Goodbye.");

        writeFile(fixture.folder / "added.txt", "new file");
        const auto refreshed = run({}, "13\n" + args + "12\n" + args + "no\n13\n" + args +
                                       "12\n" + args + "YES\r\n" + search + "13\n" + args + "0\n");
        expectOutput(refreshed, "[ADDED] added.txt");
        expectOutput(refreshed, "Cancelled.");
        expectOutput(refreshed, "Refreshed 2 file(s).");
        expectOutput(refreshed, "added.txt\nsample.txt\nMatches: 2");
        expectOutput(refreshed, "Changed: 0, Missing: 0, Added: 0, Unchanged: 2");
    });
#ifdef _WIN32
    test("incomplete scan reports no comparison and preserves the previous index", []
    {
        IndexFixture fixture;
        const auto folder = fixture.folder.u8string();
        const auto index = fixture.index.u8string();
        const auto blocked = fixture.folder / "blocked.txt";
        writeFile(blocked, "indexed before it becomes unreadable");
        expectOutput(run({"--save-index", folder, index}), "Saved 1 file(s).");
        const auto previous = readFile(fixture.index);
        const ReadLock lock(blocked, 0);
        const auto comparison = run({"--check-index", folder, index});
        check(comparison.status == 2 && comparison.output.empty() &&
              comparison.errors.find("Scan incomplete") != std::string::npos,
              "An incomplete comparison reported index changes");
        const auto result = run({"--refresh-index", folder, index}, "YES\n");
        check(result.status == 2 && result.errors.find("Scan incomplete") != std::string::npos &&
              readFile(fixture.index) == previous && !hasTemporaryIndex(fixture.fixture.root),
              "An incomplete scan modified the previous index");
    });
    test("Windows replacement failure preserves the old index and cleans its temporary file", []
    {
        IndexFixture fixture;
        const auto folder = fixture.folder.u8string();
        const auto index = fixture.index.u8string();
        expectOutput(run({"--save-index", folder, index}), "Saved 0 file(s).");
        const auto previous = readFile(fixture.index);
        writeFile(fixture.folder / "new.txt", "new");
        const ReadLock lock(fixture.index, FILE_SHARE_READ);
        const auto result = run({"--refresh-index", folder, index}, "YES\n");
        check(result.status == 1 && result.errors.find("Could not publish the index") != std::string::npos &&
              readFile(fixture.index) == previous && !hasTemporaryIndex(fixture.fixture.root),
              "Failed replacement did not preserve the previous index");
    });
#endif
    test("rule checking, evaluation and preview route without moving files", []
    {
        Fixture fixture;
        const auto folder = fixture.root / "files";
        fs::create_directory(folder);
        const auto report = folder / "report.pdf";
        writeFile(report, "report");
        const auto rules = fixture.root / "rules.txt";
        writeFile(rules, ".pdf=Documents\n");
        const auto root = folder.u8string();
        const auto config = rules.u8string();
        expectOutput(run({"--check-rules", config}), "Loaded rules: 1");
        expectOutput(run({"--evaluate-rules", root, config}), "report.pdf -> Documents/report.pdf");
        expectOutput(run({"--dry-run", root, config}), "[DRY RUN: move proposed]");
        check(fs::is_regular_file(report) && !fs::exists(folder / "Documents") &&
              !fs::exists(folder / ".folderflow-undo"), "Preview modified the fixture");
    });
    test("duplicate CLI and menu agree without changing files", []
    {
        Fixture fixture;
        const auto folder = fixture.root / "files";
        fs::create_directory(folder);
        writeFile(folder / "first.bin", "same");
        writeFile(folder / "second.bin", "same");
        const auto root = folder.u8string();
        const auto direct = run({"--find-duplicates", root});
        const auto menu = run({}, "7\n" + root + "\n0\n");
        expectOutput(direct, "Confirmed groups: 1");
        expectOutput(menu, "Confirmed groups: 1");
        check(menu.output.find("Potential reclaimable logical bytes: 4") != std::string::npos &&
              fs::is_regular_file(folder / "first.bin") &&
              fs::is_regular_file(folder / "second.bin") &&
              fs::directory_iterator(folder) != fs::directory_iterator{},
              "Duplicate report modified files");
    });
    test("quarantine CLI requires YES and restores only by chosen ID", []
    {
        Fixture fixture;
        const auto folder = fixture.root.u8string();
        const auto source = fixture.root / "report.pdf";
        writeFile(source, "original bytes");
        expectOutput(run({"--quarantine", folder, "report.pdf"}, "no\n"), "Cancelled.");
        check(fs::exists(source) && !fs::exists(fixture.root / ".folderflow-quarantine"),
              "Cancellation moved a file");
        const auto moved = run({"--quarantine", folder, "report.pdf"}, "YES\n");
        expectOutput(moved, "QUARANTINED report.pdf ID: ");
        const auto id = moved.output.substr(moved.output.find("ID: ") + 4, 32);
        check(!fs::exists(source), "Confirmed quarantine did not move selected file");
        expectOutput(run({"--list-quarantine", folder}), (id + " QUARANTINED").c_str());
        expectOutput(run({"--restore-quarantine", folder, id}, "\n"), "Cancelled.");
        check(!fs::exists(source), "Restore cancellation moved a file");
        expectOutput(run({"--restore-quarantine", folder, id}, "YES\n"), "RESTORED report.pdf");
        check(fs::exists(source) && !fs::exists(fixture.root / ".folderflow-quarantine" / id / "payload"),
              "Recovery did not restore selected file");
    });
    test("menu quarantine, list and restore use the CLI confirmation", []
    {
        Fixture fixture;
        const auto folder = fixture.root.u8string();
        const auto source = fixture.root / "report.pdf";
        writeFile(source, "original bytes");
        const auto cancelled = run({}, "8\n" + folder + "\nreport.pdf\nno\n0\n");
        expectOutput(cancelled, "Cancelled.");
        check(fs::exists(source), "Menu bypassed confirmation");
        const auto moved = run({}, "8\n" + folder + "\nreport.pdf\nYES\n9\n" + folder + "\n0\n");
        expectOutput(moved, "QUARANTINED report.pdf ID: ");
        expectOutput(moved, " QUARANTINED report.pdf ->");
        const auto id = moved.output.substr(moved.output.find("ID: ") + 4, 32);
        const auto restored = run({}, "10\n" + folder + "\n" + id + "\nYES\n0\n");
        expectOutput(restored, "RESTORED report.pdf");
        check(fs::exists(source), "Menu did not restore file");
    });
    test("organize and undo honor platform support", []
    {
        Fixture fixture;
        const auto folder = fixture.root / "files";
        fs::create_directory(folder);
        const auto report = folder / "report.pdf";
        const auto target = folder / "Documents" / "report.pdf";
        writeFile(report, "report");
        const auto rules = fixture.root / "rules.txt";
        writeFile(rules, ".pdf=Documents\n");
        const auto root = folder.u8string();
        const auto organize = run({"--organize", root, rules.u8string()});
#ifdef _WIN32
        expectOutput(organize, "MOVED: report.pdf -> Documents/report.pdf");
        check(!fs::exists(report) && fs::is_regular_file(target), "File was not moved");
        expectOutput(run({"--undo", root}), "RESTORED: Documents/report.pdf -> report.pdf");
        check(!fs::exists(target.parent_path()), "Undo did not remove the empty folder");
#else
        check(organize.status == 1 && organize.errors.find("Windows only") != std::string::npos,
              "Expected the organization platform error");
        const auto undo = run({"--undo", root});
        check(undo.status == 1 && undo.errors.find("Windows only") != std::string::npos,
              "Expected the undo platform error");
#endif
        check(fs::is_regular_file(report) && !fs::exists(target), "Unexpected file locations");
    });

    std::cout << "CLI RESULT: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
