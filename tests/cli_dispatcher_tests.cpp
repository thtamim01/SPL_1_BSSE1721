#include "../src/cli_dispatcher.hpp"
#include "../src/fnv1a.hpp"
#include "../src/snapshot_manifest.hpp"
#include "../src/version_store.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>
#endif

namespace
{
namespace fs = std::filesystem;

struct SkipTest : std::runtime_error { using std::runtime_error::runtime_error; };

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
struct OrganizationFixture
{
    Fixture fixture;
    const fs::path folder = fixture.root / "files";
    const fs::path rules = fixture.root / "rules.txt";
    const fs::path history = folder / ".folderflow-undo";
    const fs::path active = history / "moves.log";

    OrganizationFixture()
    {
        fs::create_directory(folder);
        writeFile(rules, ".txt=Documents\n.log=Logs\n");
    }

    Result organize() const { return run({"--organize", folder.u8string(), rules.u8string()}); }
    Result undo() const { return run({"--undo", folder.u8string()}); }
};

// Deny adding names to this disposable directory without changing its children's ACLs.
class ArchivePermissionBlock
{
public:
    explicit ArchivePermissionBlock(const fs::path& directory) : name_(directory.native())
    {
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        if (GetNamedSecurityInfoW(name_.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                  nullptr, nullptr, &original_, nullptr, &descriptor) != ERROR_SUCCESS)
            throw SkipTest("Cannot read the disposable directory ACL");
        security_.reset(descriptor);

        alignas(DWORD) unsigned char sid[SECURITY_MAX_SID_SIZE];
        DWORD sidBytes = sizeof(sid);
        if (!CreateWellKnownSid(WinWorldSid, nullptr, sid, &sidBytes))
            throw SkipTest("Cannot initialize the disposable ACL fixture");
        EXPLICIT_ACCESSW deny{};
        deny.grfAccessPermissions = FILE_ADD_FILE;
        deny.grfAccessMode = DENY_ACCESS;
        deny.grfInheritance = NO_INHERITANCE;
        BuildTrusteeWithSidW(&deny.Trustee, sid);
        PACL denied = nullptr;
        if (SetEntriesInAclW(1, &deny, original_, &denied) != ERROR_SUCCESS)
            throw SkipTest("Cannot construct a disposable deny ACL");
        const std::unique_ptr<void, decltype(&LocalFree)> cleanup(denied, LocalFree);
        if (setAcl(denied) != ERROR_SUCCESS)
            throw SkipTest("Cannot apply a deny ACL to the disposable undo directory");
        active_ = true;
    }

    ~ArchivePermissionBlock()
    {
        if (active_)
            setAcl(original_);
    }

    void restore()
    {
        check(setAcl(original_) == ERROR_SUCCESS, "Could not restore the disposable directory ACL");
        active_ = false;
    }

private:
    DWORD setAcl(PACL acl)
    {
        return SetNamedSecurityInfoW(name_.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                     nullptr, nullptr, acl, nullptr);
    }

    std::wstring name_;
    PACL original_ = nullptr;
    std::unique_ptr<void, decltype(&LocalFree)> security_{nullptr, LocalFree};
    bool active_ = false;
};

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

class CleanupConfirmationBuffer : public std::streambuf
{
public:
    explicit CleanupConfirmationBuffer(std::function<void()> beforeAnswer)
        : beforeAnswer_(std::move(beforeAnswer)) {}

protected:
    int_type underflow() override
    {
        if (offered_)
            return traits_type::eof();
        offered_ = true;
        beforeAnswer_();
        setg(answer_, answer_, answer_ + sizeof(answer_) - 1);
        return traits_type::to_int_type(*gptr());
    }

private:
    std::function<void()> beforeAnswer_;
    char answer_[5] = "YES\n";
    bool offered_ = false;
};

fs::path distinctShortPath(const fs::path& directory)
{
    const DWORD capacity = GetShortPathNameW(directory.c_str(), nullptr, 0);
    if (!capacity)
        throw SkipTest("Windows short-path lookup is unavailable");
    std::wstring alias(capacity, L'\0');
    const DWORD length = GetShortPathNameW(directory.c_str(), alias.data(), capacity);
    if (!length || length >= capacity)
        throw SkipTest("Windows short-path lookup is unavailable");
    alias.resize(length);
    const fs::path shortPath(alias);
    if (CompareStringOrdinal(shortPath.filename().c_str(), -1, directory.filename().c_str(), -1, TRUE) ==
        CSTR_EQUAL)
        throw SkipTest("The disposable volume does not provide an alternate 8.3 name");
    return shortPath;
}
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
    int skipped = 0;
    const auto test = [&](const char* name, auto body)
    {
        try
        {
            body();
            ++passed;
            std::cout << "PASS " << name << '\n';
        }
        catch (const SkipTest& error)
        {
            ++skipped;
            std::cout << "SKIP " << name << ": " << error.what() << '\n';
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

    test("root and nested undo data stay out of scans, indexes, analysis and duplicates", []
    {
        IndexFixture fixture;
        const auto rootUndo = fixture.folder / ".folderflow-undo";
#ifdef _WIN32
        const auto nestedUndo = fixture.folder / "nested" / ".FOLDERFLOW-UNDO";
#else
        const auto nestedUndo = fixture.folder / "nested" / ".folderflow-undo";
#endif
        fs::create_directory(rootUndo);
        fs::create_directories(nestedUndo / "deep");
        writeFile(rootUndo / "moves.log", "same");
        writeFile(nestedUndo / "deep" / "history.txt", "same");
        writeFile(fixture.folder / "ordinary.txt", "same");
        const auto folder = fixture.folder.u8string();
        expectOutput(run({"--scan", folder}), "Total Files: 1");
        expectOutput(run({"--analyze-storage", folder}), "Measured storage: 4 bytes");
        expectOutput(run({"--save-index", folder, fixture.index.u8string()}), "Saved 1 file(s).");
        expectOutput(run({"--find-duplicates", folder}), "Confirmed groups: 0");
        for (const auto& path : {rootUndo, nestedUndo, nestedUndo / "deep"})
            check(run({"--scan", path.u8string()}).status == 1, "Protected scan root was accepted");
        check(run({"--quarantine", folder, ".folderflow-undo/moves.log"}, "YES\n").status == 1 &&
              run({"--quarantine", (nestedUndo / "deep").u8string(), "history.txt"}, "YES\n").status == 1 &&
              fs::exists(rootUndo / "moves.log") && fs::exists(nestedUndo / "deep" / "history.txt"),
              "Quarantine accepted protected journal data");
        const auto other = fixture.fixture.root / "other";
        fs::create_directory(other);
        check(run({"--save-index", other.u8string(), (rootUndo / "new.index").u8string()}).status == 1,
              "An index was written inside protected data");
    });
#ifdef _WIN32
    test("two organization and undo cycles archive independent journals", []
    {
        OrganizationFixture fixture;
        const auto original = fixture.folder / "first.txt";
        writeFile(original, "first bytes");
        expectOutput(fixture.organize(), "An active recovery journal is available");
        expectOutput(fixture.undo(), "Archived completed journal: moves-1.log");
        const auto first = readFile(fixture.history / "moves-1.log");
        check(!fs::exists(fixture.active) && readFile(original) == "first bytes",
              "First undo did not finish");
        expectOutput(fixture.undo(), "Nothing to undo");
        writeFile(fixture.folder / "second.txt", "second bytes");
        expectOutput(fixture.organize(), "Organization moved 2 file(s).");
        expectOutput(fixture.undo(), "Archived completed journal: moves-2.log");
        check(!fs::exists(fixture.active) && readFile(fixture.history / "moves-1.log") == first &&
              readFile(original) == "first bytes" && readFile(fixture.folder / "second.txt") == "second bytes",
              "Second cycle changed first-cycle recovery history or contents");
        expectOutput(fixture.undo(), "Nothing to undo");
    });
    test("legacy V1 journals can be recovered and already-completed journals can be archived", []
    {
        for (bool completed : {false, true})
        {
            OrganizationFixture fixture;
            fs::create_directory(fixture.history);
            fs::create_directory(fixture.folder / "Documents");
            const auto original = fixture.folder / "file.txt";
            const auto moved = fixture.folder / "Documents" / "file.txt";
            writeFile(completed ? original : moved, "legacy bytes");
            if (completed)
                check(fs::remove(fixture.folder / "Documents"), "Could not stage completed legacy cleanup");
            std::string records = "FOLDERFLOW_MOVE_JOURNAL_V1\nCREATED \"Documents\"\n"
                                  "PENDING \"file.txt\" \"Documents/file.txt\"\nMOVED\n";
            if (completed)
                records += "UNDONE\nCLEANUP\n";
            writeFile(fixture.active, records.c_str());
            const auto result = fixture.undo();
            expectOutput(result, "Archived completed journal: moves-1.log");
            check((result.output.find("RESTORED:") != std::string::npos) != completed &&
                  readFile(original) == "legacy bytes" && !fs::exists(moved) && !fs::exists(fixture.active),
                  "Legacy V1 state was replayed or finalized incorrectly");
            if (completed)
                check(readFile(fixture.history / "moves-1.log") == records, "Completed legacy bytes changed");
        }
    });
    test("undo restores three moves in strict reverse order", []
    {
        OrganizationFixture fixture;
        for (const char* name : {"a.txt", "b.txt", "c.txt"})
            writeFile(fixture.folder / name, name);
        expectOutput(fixture.organize(), "Organization moved 3 file(s).");
        expectOutput(fixture.undo(), "RESTORED: Documents/c.txt -> c.txt\n"
                                     "RESTORED: Documents/b.txt -> b.txt\n"
                                     "RESTORED: Documents/a.txt -> a.txt\n");
        for (const char* name : {"a.txt", "b.txt", "c.txt"})
            check(readFile(fixture.folder / name) == name, "Restored bytes differ");
    });
    test("active recovery blocks organization and an undo conflict preserves partial progress", []
    {
        OrganizationFixture fixture;
        const auto first = fixture.folder / "a.txt";
        const auto last = fixture.folder / "z.txt";
        writeFile(first, "original a");
        writeFile(last, "original z");
        expectOutput(fixture.organize(), "Organization moved 2 file(s).");
        const auto before = readFile(fixture.active);
        check(fixture.organize().status == 2 && readFile(fixture.active) == before,
              "An active session was replaced");
        writeFile(first, "keep the conflict");
        const auto blocked = fixture.undo();
        check(blocked.status == 2 && blocked.errors.find("Undo blocked") != std::string::npos &&
              readFile(first) == "keep the conflict" && readFile(last) == "original z" &&
              readFile(fixture.folder / "Documents" / "a.txt") == "original a" &&
              readFile(fixture.active) == before + "UNDONE\n",
              "Undo overwrote a conflict or lost partial progress");
        fs::rename(first, fixture.fixture.root / "conflict.txt");
        expectOutput(fixture.undo(), "RESTORED: Documents/a.txt -> a.txt");
        check(readFile(first) == "original a" && readFile(fixture.fixture.root / "conflict.txt") == "keep the conflict",
              "Retry did not resume at the outstanding move");
    });
    test("a missing moved file is ambiguous and is never marked undone", []
    {
        OrganizationFixture fixture;
        const auto original = fixture.folder / "a.txt";
        writeFile(original, "a");
        expectOutput(fixture.organize(), "Organization moved 1 file(s).");
        fs::rename(fixture.folder / "Documents" / "a.txt", fixture.fixture.root / "moved-by-user.txt");
        writeFile(original, "different file");
        const auto before = readFile(fixture.active);
        check(fixture.undo().status == 2 && readFile(fixture.active) == before &&
              readFile(original) == "different file" && !fs::exists(fixture.history / "moves-1.log"),
              "A missing destination was mistaken for a durable restore");
    });
    test("malformed and incomplete legacy journals are retained", []
    {
        for (const char* records : {"INVALID\n", "FOLDERFLOW_MOVE_JOURNAL_V1\nCREATED \"..\"\n",
                                    "FOLDERFLOW_MOVE_JOURNAL_V1\nPENDING \"x.txt\" \"Documents/x.txt\"\n",
                                    "FOLDERFLOW_MOVE_JOURNAL_V1\nPENDING \"x.txt\" \"Documents/x.txt\"\nMOVED",
                                    "FOLDERFLOW_MOVE_JOURNAL_V1\nPENDING \"x.txt\" \"Documents/x.txt\"\nMOVED\n"
                                    "PENDING \"x.txt\" \"Documents/x.txt\"\nMOVED\n"})
        {
            OrganizationFixture fixture;
            fs::create_directory(fixture.history);
            writeFile(fixture.active, records);
            check(fixture.undo().status == 2 && fixture.organize().status == 2 &&
                  readFile(fixture.active) == records && !fs::exists(fixture.history / "moves-1.log"),
                  "A damaged log was changed or archived");
        }
    });
    test("cleanup refuses an unpaired folder creation record", []
    {
        for (const char* records : {
                 "FOLDERFLOW_MOVE_JOURNAL_V1\nCREATED \"PreExisting\"\n",
                 "FOLDERFLOW_MOVE_JOURNAL_V1\nCREATED \"PreExisting\"\n"
                 "PENDING \"a.txt\" \"Documents/a.txt\"\nMOVED\n"})
        {
            OrganizationFixture fixture;
            fs::create_directory(fixture.history);
            const auto preExisting = fixture.folder / "PreExisting";
            const auto moved = fixture.folder / "Documents" / "a.txt";
            fs::create_directory(preExisting);
            fs::create_directory(moved.parent_path());
            writeFile(moved, "keep moved bytes");
            writeFile(fixture.active, records);
            check(fixture.undo().status == 2 && fs::is_directory(preExisting) &&
                  readFile(moved) == "keep moved bytes" && readFile(fixture.active) == records &&
                  !fs::exists(fixture.history / "moves-1.log"), "Unpaired creation allowed cleanup or replay");
        }
    });
    test("a failed move is archived only when its original file remains", []
    {
        OrganizationFixture fixture;
        fs::create_directory(fixture.history);
        const auto original = fixture.folder / "a.txt";
        const auto destination = fixture.folder / "Documents" / "a.txt";
        fs::create_directory(destination.parent_path());
        writeFile(destination, "keep the destination");
        const char* records = "FOLDERFLOW_MOVE_JOURNAL_V1\n"
                              "PENDING \"a.txt\" \"Documents/a.txt\"\nFAILED\n";
        writeFile(fixture.active, records);
        check(fixture.undo().status == 2 && readFile(fixture.active) == records &&
              readFile(destination) == "keep the destination" && !fs::exists(fixture.history / "moves-1.log"),
              "An ambiguous failed move was archived");
        writeFile(original, "keep the source");
        expectOutput(fixture.undo(), "Archived completed journal: moves-1.log");
        check(readFile(original) == "keep the source" && readFile(destination) == "keep the destination" &&
              readFile(fixture.history / "moves-1.log") == records && !fs::exists(fixture.active),
              "A consistent failed move was replayed or lost");
    });
    test("archive collisions preserve earlier history", []
    {
        OrganizationFixture fixture;
        fs::create_directory(fixture.history);
        writeFile(fixture.history / "moves-1.log", "earlier history");
        writeFile(fixture.folder / "a.txt", "a");
        expectOutput(fixture.organize(), "Organization moved 1 file(s).");
        expectOutput(fixture.undo(), "Archived completed journal: moves-2.log");
        check(readFile(fixture.history / "moves-1.log") == "earlier history", "Existing archive was overwritten");
    });
    test("failed archival retains the finished session and can be retried", []
    {
        OrganizationFixture fixture;
        const auto original = fixture.folder / "a.txt";
        writeFile(original, "restored content");
        expectOutput(fixture.organize(), "Organization moved 1 file(s).");
        ArchivePermissionBlock permission(fixture.history);
        const auto result = fixture.undo();
        check(result.status == 2 && result.errors.find("Could not archive") != std::string::npos &&
              readFile(original) == "restored content" && fs::exists(fixture.active) &&
              !fs::exists(fixture.history / "moves-1.log"),
              "Failed archival did not leave the completed journal active");
        const auto finished = readFile(fixture.active);
        check(fixture.organize().status == 2 && readFile(fixture.active) == finished,
              "Archive failure did not block a new organization");
        permission.restore();
        const auto retried = fixture.undo();
        expectOutput(retried, "Archived completed journal: moves-1.log");
        check(retried.output.find("RESTORED:") == std::string::npos &&
              readFile(fixture.history / "moves-1.log") == finished && !fs::exists(fixture.active),
              "Archive retry replayed a completed move");
    });
    test("unexpected files and folders in the undo area are preserved", []
    {
        OrganizationFixture fixture;
        fs::create_directories(fixture.history / "user-folder");
        writeFile(fixture.history / "user-folder" / "keep.txt", "keep");
        writeFile(fixture.history / "user-file.txt", "preserve");
        check(fixture.undo().status == 2 && fixture.organize().status == 2 &&
              readFile(fixture.history / "user-folder" / "keep.txt") == "keep" &&
              readFile(fixture.history / "user-file.txt") == "preserve",
              "Unexpected journal area contents were silently altered");
    });
    test("cleanup preserves nonempty created folders and all pre-existing folders", []
    {
        OrganizationFixture fixture;
        fs::create_directory(fixture.folder / "Logs");
        writeFile(fixture.folder / "a.txt", "a");
        writeFile(fixture.folder / "b.log", "b");
        expectOutput(fixture.organize(), "Organization moved 2 file(s).");
        writeFile(fixture.folder / "Documents" / "unrelated.bin", "keep");
        expectOutput(fixture.undo(), "KEPT FOLDER: Documents");
        check(fs::is_directory(fixture.folder / "Logs") && fs::is_empty(fixture.folder / "Logs") &&
              readFile(fixture.folder / "Documents" / "unrelated.bin") == "keep",
              "Cleanup removed a pre-existing folder or unrelated content");
    });
    test("Windows rejects a linked active journal without following it", []
    {
        OrganizationFixture fixture;
        fs::create_directory(fixture.history);
        const auto other = fixture.fixture.root / "elsewhere.log";
        writeFile(other, "FOLDERFLOW_MOVE_JOURNAL_V1\n");
        if (!CreateSymbolicLinkW(fixture.active.c_str(), other.c_str(), 2))
            throw SkipTest("Windows could not create the disposable file symlink");
        check(fixture.undo().status == 2 && fixture.organize().status == 2 &&
              readFile(other) == "FOLDERFLOW_MOVE_JOURNAL_V1\n", "A linked active journal was followed");
    });
    test("Windows refuses a short-name alias of the undo directory", []
    {
        OrganizationFixture fixture;
        fs::create_directory(fixture.history);
        writeFile(fixture.active, "FOLDERFLOW_MOVE_JOURNAL_V1\n");
        const auto shortPath = distinctShortPath(fixture.history);
        check(run({"--scan", shortPath.u8string()}).status == 1 &&
              run({"--quarantine", fixture.folder.u8string(),
                   (shortPath.filename() / "moves.log").u8string()}, "YES\n").status == 1 &&
              fs::exists(fixture.active), "An 8.3 alias exposed a recovery journal");
    });
    test("version storage stays protected through a Windows short-name alias", []
    {
        Fixture fixture;
        const auto root = fixture.root.u8string();
        writeFile(fixture.root / "report.txt", "version source");
        expectOutput(run({"--version-save", root, "report.txt", "--new"}), "Saved version content.");
        const auto store = fixture.root / ".folderflow-versions";
        const auto alias = distinctShortPath(store);
        const auto marker = (alias.filename() / "store.ffv").u8string();
        check(run({"--scan", alias.u8string()}).status == 1 &&
              run({"--version-list", alias.u8string()}).status == 1 &&
              run({"--version-chunks", alias.u8string()}).status == 1 &&
              run({"--version-save", root, marker, "--new"}).status == 1 &&
              run({"--version-restore", root, "0000000000000001", "0000000000000001",
                   "--to", (alias.filename() / "recovered.txt").u8string()}).status == 1 &&
              run({"--quarantine", root, marker}, "YES\n").status == 1 &&
              readFile(store / "store.ffv") == "FOLDERFLOW_VERSION_STORE 1\n",
              "An 8.3 alias exposed version storage");
    });
    test("version publication failure preserves existing history and permits retry", []
    {
        Fixture fixture;
        const auto root = fixture.root.u8string();
        const auto source = fixture.root / "report.txt";
        const auto store = fixture.root / ".folderflow-versions";
        const auto history = store / "files" / "0000000000000001";
        const auto original = history / "0000000000000001.ffv";
        const auto next = history / "0000000000000002.ffv";
        writeFile(source, "first capture");
        expectOutput(run({"--version-save", root, "report.txt", "--new"}),
                     "File ID: 0000000000000001");
        const auto old = readFile(original);
        writeFile(source, "revised capture");

        ArchivePermissionBlock permission(history);
        const auto failed = run({"--version-save", root, "report.txt", "--file-id", "0000000000000001"});
        const auto orphan = store / "chunks" / "0000000000000002.bin";
        const auto refsAfterFailure = run({"--version-chunks", root});
        check(failed.status == 2 && failed.errors.find("Could not publish the version") != std::string::npos &&
              readFile(original) == old && !fs::exists(next) && !fs::is_empty(store / "staging") &&
              readFile(orphan) == "revised capture" && refsAfterFailure.status == 0 &&
              refsAfterFailure.output.find("Chunk: 0000000000000001 | Bytes: 13 | References: 1") != std::string::npos &&
              refsAfterFailure.output.find("Chunk: 0000000000000002") == std::string::npos &&
              refsAfterFailure.output.find("Logical chunk references: 1\n") != std::string::npos &&
              refsAfterFailure.output.find("Orphan chunk files: 1\n") != std::string::npos &&
              refsAfterFailure.output.find("Orphan payload bytes (file lengths): 15\n") != std::string::npos,
              "A failed publication changed committed history or failed to retain the pending file");
        permission.restore();

        const auto retry = run({"--version-save", root, "report.txt", "--file-id", "0000000000000001"});
        expectOutput(retry, "Version: 0000000000000002");
        check(readFile(original) == old && readFile(orphan) == "revised capture" &&
              readFile(next).find("CHUNK 0000000000000003 ") != std::string::npos,
              "Retry changed a committed version or reused the orphan's ID");
    });
    test("chunk publication failure leaves previous objects and versions intact", []
    {
        Fixture fixture;
        const auto root = fixture.root.u8string();
        const auto source = fixture.root / "report.txt";
        const auto store = fixture.root / ".folderflow-versions";
        const auto chunks = store / "chunks";
        const auto history = store / "files" / "0000000000000001";
        const auto first = history / "0000000000000001.ffv";
        const auto next = history / "0000000000000002.ffv";
        writeFile(source, "first capture");
        expectOutput(run({"--version-save", root, "report.txt", "--new"}), "Saved version content.");
        const auto old = readFile(first);
        writeFile(source, "changed");

        ArchivePermissionBlock permission(chunks);
        const auto failed = run({"--version-save", root, "report.txt", "--file-id", "0000000000000001"});
        check(failed.status == 2 && failed.errors.find("publish chunk") != std::string::npos &&
              !fs::exists(next) && !fs::exists(chunks / "0000000000000002.bin") &&
              !fs::is_empty(store / "staging") && readFile(first) == old &&
              readFile(chunks / "0000000000000001.bin") == "first capture",
              "A refused chunk publication changed committed data");
        permission.restore();
        expectOutput(run({"--version-save", root, "report.txt", "--file-id", "0000000000000001"}),
                     "Version: 0000000000000002");
        check(readFile(chunks / "0000000000000002.bin") == "changed",
              "Retry did not publish the expected bytes");
    });
    test("cleanup revalidates added or rewritten candidates after confirmation", []
    {
        for (const bool added : {false, true})
        {
            Fixture fixture;
            const auto root = fixture.root.u8string();
            const auto chunks = fixture.root / ".folderflow-versions" / "chunks";
            const auto orphan = chunks / "0000000000000002.bin";
            const auto other = chunks / "0000000000000003.bin";
            writeFile(fixture.root / "source.txt", "live");
            expectOutput(run({"--version-save", root, "source.txt", "--new"}), "Saved version content.");
            writeFile(orphan, "before");
            CleanupConfirmationBuffer buffer([&]()
            {
                expectOutput(run({"--version-list", root}), "source.txt");
                writeFile(added ? other : orphan, "change");
            });
            std::istream input(&buffer);
            const auto stale = run({"--version-cleanup", root, "--apply"}, input);
            check(stale.status == 1 && stale.errors.find("plan changed") != std::string::npos &&
                  readFile(orphan) == (added ? "before" : "change") &&
                  (!added || readFile(other) == "change"),
                  "Cleanup applied a stale confirmation");
            expectOutput(run({"--version-cleanup", root, "--apply"}, "YES\n"),
                         added ? "Deleted chunks: 2" : "Deleted chunks: 1");
        }
    });

    test("cleanup cannot apply while another operation takes the lock during confirmation", []
    {
        Fixture fixture;
        const auto root = fixture.root.u8string();
        const auto store = fixture.root / ".folderflow-versions";
        const auto orphan = store / "chunks" / "0000000000000002.bin";
        writeFile(fixture.root / "source.txt", "live");
        expectOutput(run({"--version-save", root, "source.txt", "--new"}), "Saved version content.");
        writeFile(orphan, "orphan");
        std::unique_ptr<ReadLock> busy;
        CleanupConfirmationBuffer buffer([&]() { busy = std::make_unique<ReadLock>(store / "store.lock", 0); });
        std::istream input(&buffer);
        const auto blocked = run({"--version-cleanup", root, "--apply"}, input);
        check(blocked.status == 2 && blocked.errors.find("store is busy") != std::string::npos &&
              readFile(orphan) == "orphan", "Cleanup did not respect the reacquired lock");
    });

    test("cleanup stops after a failed deletion and reports remaining orphans", []
    {
        Fixture fixture;
        const auto root = fixture.root.u8string();
        const auto chunks = fixture.root / ".folderflow-versions" / "chunks";
        const auto first = chunks / "0000000000000002.bin";
        const auto locked = chunks / "0000000000000003.bin";
        writeFile(fixture.root / "source.txt", "live");
        expectOutput(run({"--version-save", root, "source.txt", "--new"}), "Saved version content.");
        writeFile(first, "first");
        writeFile(locked, "locked");
        {
            const ReadLock hold(locked, FILE_SHARE_READ);
            const auto result = run({"--version-cleanup", root, "--apply"}, "YES\n");
            check(result.status == 2 && result.errors.find("0000000000000003") != std::string::npos &&
                  result.output.find("Deleted chunks: 1") != std::string::npos &&
                  result.output.find("Failed deletions: 1") != std::string::npos &&
                  result.output.find("Remaining orphan chunks: 1") != std::string::npos &&
                  !fs::exists(first) && readFile(locked) == "locked",
                  "Cleanup misreported a partial deletion or changed the locked object");
        }
        expectOutput(run({"--version-cleanup", root, "--apply"}, "YES\n"), "Deleted chunks: 1");
        check(readFile(chunks / "0000000000000001.bin") == "live", "Cleanup changed the live object");
    });

#ifdef FOLDERFLOW_VERSION_TESTING
    test("restore publication preserves a destination created after reconstruction", []
    {
        Fixture fixture;
        const auto root = fixture.root.u8string();
        const auto record = fixture.root / ".folderflow-versions" / "files" /
                            "0000000000000001" / "0000000000000001.ffv";
        const auto orphan = fixture.root / "._folderflow_restore_11111111111111111111111111111111.tmp";
        writeFile(fixture.root / "source.txt", "original bytes");
        writeFile(orphan, "unrelated temporary");
        expectOutput(run({"--version-save", root, "source.txt", "--new"}), "Saved version content.");
        const auto manifest = readFile(record);
        const char* const args[]{"folderflow", "--version-restore", root.c_str(), "0000000000000001",
                                 "0000000000000001", "--to", "restored.txt"};
        std::ostringstream output;
        std::ostringstream errors;
        const int status = folderflow::runVersionCommandWithRestoreHook(7, args,
            [](const fs::path& destination) { writeFile(destination, "concurrent occupant"); },
            output, errors);
        check(status == 1 && output.str().empty() &&
              errors.str().find("already exists") != std::string::npos &&
              readFile(fixture.root / "restored.txt") == "concurrent occupant" &&
              readFile(orphan) == "unrelated temporary" && readFile(record) == manifest,
              "A destination conflict changed an existing file or committed version");
        for (const auto& entry : fs::directory_iterator(fixture.root))
            check(entry.path() == orphan || entry.path().filename().u8string().find("._folderflow_restore_") != 0,
                  "The failed restore left its own temporary or removed an unrelated one");
    });

    test("colliding lookup keys preserve distinct bytes and real fingerprints", []
    {
        Fixture fixture;
        const auto root = fixture.root.u8string();
        const auto source = fixture.root / "report.txt";
        const auto store = fixture.root / ".folderflow-versions";
        const char* const args[]{"folderflow", "--version-save", root.c_str(), "report.txt", "--new"};
        const auto saveWithCollision = [&]()
        {
            std::ostringstream output;
            std::ostringstream errors;
            const int status = folderflow::runVersionCommandWithCollidingBuckets(5, args, output, errors);
            return Result{status, output.str(), errors.str()};
        };

        writeFile(source, "abc");
        expectOutput(saveWithCollision(), "Chunk: 0000000000000001 3 e71fa2190541574b");
        writeFile(source, "xyz");
        expectOutput(saveWithCollision(), "Chunk: 0000000000000002 3 bff4aa198026f420");
        expectOutput(saveWithCollision(), "Chunk: 0000000000000002 3 bff4aa198026f420");
        check(readFile(store / "chunks" / "0000000000000001.bin") == "abc" &&
              readFile(store / "chunks" / "0000000000000002.bin") == "xyz" &&
              !fs::exists(store / "chunks" / "0000000000000003.bin"),
              "The collision caused distinct bytes to be merged or equal bytes to be stored again");
        const auto report = run({"--version-chunks", root});
        check(report.status == 0 &&
              report.output.find("Chunk: 0000000000000001 | Bytes: 3 | References: 1") != std::string::npos &&
              report.output.find("Chunk: 0000000000000002 | Bytes: 3 | References: 2") != std::string::npos,
              "Colliding buckets changed the reference counts");
    });
#endif
#endif

#ifdef _WIN32
    test("snapshot rejects invalid names before Win32 can alias them to protected entries", []
    {
        Fixture fixture;
        fs::create_directory(fixture.root / ".git");
        const auto root = fixture.root.u8string();
        for (const auto* name : {L".git.", L".git "})
        {
            struct RawDirectory
            {
                std::wstring path;
                ~RawDirectory() { if (!path.empty()) RemoveDirectoryW(path.c_str()); }
            };
            const auto path = LR"(\\?\)" + (fixture.root / name).wstring();
            if (!CreateDirectoryW(path.c_str(), nullptr))
                throw SkipTest("Windows could not create the verbatim NTFS name");
            const RawDirectory owned{path};
            const auto failed = run({"--snapshot-create", root});
            const auto listed = run({"--snapshot-list", root});
            check(failed.status == 2 && failed.errors.find("Invalid snapshot entry path") != std::string::npos &&
                  listed.status == 0 && listed.output.find("No folder snapshots") != std::string::npos,
                  "A DOS alias hid an invalid entry and allowed snapshot publication");
        }
        const auto retry = run({"--snapshot-create", root});
        check(retry.status == 0 && retry.output.find("Snapshot ID: 0000000000000001") != std::string::npos,
              "The ordinary protected directory should still be excluded");
    });
#endif
    test("snapshot parser validates checksummed tree structure and grammar", []
    {
        const auto decode = [](std::string_view path) -> std::optional<fs::path> { return fs::u8path(path); };
        const std::string prefix = "FOLDERFLOW_SNAPSHOT 1\nSNAPSHOT 0000000000000001\nCREATED_FILETIME ";
        const auto complete = [&](const std::string& content)
        {
            const auto body = prefix + content + "END\n";
            std::ostringstream record;
            record << body << "MANIFEST_FNV64 " << std::hex << std::setw(16) << std::setfill('0')
                   << folderflow::appendFnv1a(folderflow::fnv1aOffset, body) << '\n';
            return record.str();
        };
        const auto valid = complete("1\nDIRECTORIES 2\nFILES 0\nDIR \"a\"\nDIR \"a/b\"\n");
        check(folderflow::parseSnapshot(valid, 1, decode).has_value(), "Valid tree was rejected");
        for (const auto* content : {
            "1\nDIRECTORIES 1\nFILES 0\nDIR \"a/b\"\n",
            "1\nDIRECTORIES 2\nFILES 0\nDIR \"a\"\nDIR \"a\"\n",
            "1\nDIRECTORIES 2\nFILES 0\nDIR \"b\"\nDIR \"a\"\n",
            "1\nDIRECTORIES 1\nFILES 0\nDIR \"a\" trailing\n",
            "01\nDIRECTORIES 0\nFILES 0\n",
            "18446744073709551616\nDIRECTORIES 0\nFILES 0\n",
            "1\nDIRECTORIES 0\nFILES 1\nFILE \"a\" 0000000000000000 0000000000000001 0000000000000000\n",
            "1\nDIRECTORIES 1\nFILES 1\nFILE \"a\" 0000000000000001 0000000000000001 0000000000000000\nDIR \"a/b\"\n"})
            check(!folderflow::parseSnapshot(complete(content), 1, decode), "Malformed checksummed tree was accepted");
#ifdef _WIN32
        check(!folderflow::parseSnapshot(complete("1\nDIRECTORIES 2\nFILES 0\nDIR \"A\"\nDIR \"a\"\n"), 1, decode),
              "Windows case collision was accepted");
#endif
    });
    test("snapshot writer and parser enforce the same count and byte limits", []
    {
        const auto decode = [](std::string_view path) -> std::optional<fs::path> { return fs::u8path(path); };
        folderflow::SnapshotManifest manifest;
        manifest.id = 1;
        manifest.created = 1;
        for (std::size_t i = 0; i < folderflow::snapshotMaxEntries; ++i)
            manifest.entries.push_back({std::to_string(100000 + i), false, 1, 1, 0});
        const auto rowsAtLimit = folderflow::serializeSnapshot(manifest, decode);
        check(rowsAtLimit && folderflow::parseSnapshot(*rowsAtLimit, 1, decode), "Row limit was rejected at the boundary");
        manifest.entries.push_back({"999999", false, 1, 1, 0});
        check(!folderflow::serializeSnapshot(manifest, decode), "Writer accepted too many rows");
        manifest.entries.pop_back();
        // These names are ordinary Windows components and remain in sorted order.
        std::size_t remaining = folderflow::snapshotMaxBytes - rowsAtLimit->size();
        for (auto& row : manifest.entries)
        {
            const auto count = std::min<std::size_t>(249, remaining);
            row.path.append(count, 'a');
            remaining -= count;
        }
        const auto bytesAtLimit = folderflow::serializeSnapshot(manifest, decode);
        check(remaining == 0 && bytesAtLimit && bytesAtLimit->size() == folderflow::snapshotMaxBytes &&
              folderflow::parseSnapshot(*bytesAtLimit, 1, decode), "Byte limit was rejected at the boundary");
        manifest.entries.back().path += 'b';
        check(!folderflow::serializeSnapshot(manifest, decode) &&
              !folderflow::parseSnapshot(*bytesAtLimit + '\n', 1, decode), "A record larger than the byte limit was accepted");
    });
    std::cout << "CLI RESULT: " << passed << " passed, " << failed << " failed, "
              << skipped << " skipped\n";
    return failed == 0 ? 0 : 1;
}
