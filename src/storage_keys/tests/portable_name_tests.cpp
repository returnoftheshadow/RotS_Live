#include "rots/storage_keys/portable_name.h"

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace rots::storage_keys;

TEST(StorageKeysPortableName, FindsEveryDeviceWhateverItsCaseOrExtension)
{
    std::vector<std::string> devices { "con", "prn", "aux", "nul", "conin$", "conout$" };
    for (char digit = '0'; digit <= '9'; ++digit) {
        devices.push_back(std::string("com") + digit);
        devices.push_back(std::string("lpt") + digit);
    }

    for (const std::string& device : devices) {
        std::string capitalized = device;
        capitalized[0] = static_cast<char>(capitalized[0] - 'a' + 'A');
        const std::array<std::string, 4> variants {
            device, capitalized, device + ".txt", device + "  .a.b"
        };
        for (const std::string& name : variants) {
            const std::optional<std::string_view> found = reserved_device_name(name);
            ASSERT_TRUE(found) << name;
            EXPECT_EQ(*found, device) << name;
            EXPECT_FALSE(is_portable_name(name)) << name;
        }
    }
}

TEST(StorageKeysPortableName, ADeviceNameIsSpelledPortablyButOtherRefusedNamesAreNot)
{
    for (const std::string_view name : { "aux", "Con.smith@example.com", "arwen" }) {
        EXPECT_TRUE(is_portable_spelling(name)) << name;
    }

    for (const std::string_view name : { "", "aux.", "aux ", "aux?", "a/b" }) {
        EXPECT_FALSE(is_portable_spelling(name)) << name;
    }
}

TEST(StorageKeysPortableName, AcceptsNamesThatOnlyResembleDevices)
{
    const std::array<std::string_view, 10> non_device_names {
        "conx", "com", "com10", "lptx", "u-con", "a.con", "con-1",
        " con", "conin", "console.txt"
    };
    for (const std::string_view name : non_device_names) {
        EXPECT_FALSE(reserved_device_name(name)) << name;
        EXPECT_TRUE(is_portable_name(name)) << name;
    }

    EXPECT_FALSE(reserved_device_name(""));
}

TEST(StorageKeysPortableName, AcceptsOnlyPrintableCharactersThatWindowsAllows)
{
    const std::string refused = "<>:\"/\\|?*~";
    for (int byte = 0; byte < 256; ++byte) {
        const char character = static_cast<char>(byte);
        const std::string name = std::string("a") + character + "b";
        const bool printable = byte >= 0x20 && byte < 0x7f;
        const bool allowed = printable && refused.find(character) == std::string::npos;
        EXPECT_EQ(is_portable_name(name), allowed) << byte;
    }

    const std::array<std::string_view, 6> invalid_names { "", ".", "..", "a.", "a ", " " };
    for (const std::string_view name : invalid_names) {
        EXPECT_FALSE(is_portable_name(name)) << '"' << name << '"';
    }

    const std::array<std::string_view, 5> sample_names {
        "bob", ".hidden", " a", "bob.30.1.500.1700000000.0", "con.smith@example.com"
    };
    for (const std::string_view name : sample_names) {
        EXPECT_EQ(is_portable_name(name), name != "con.smith@example.com") << name;
    }
}

} // namespace
