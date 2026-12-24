#include "rots/storage_keys/portable_name.h"

#include <gtest/gtest.h>

#include <string>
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
        for (const std::string name : { device, capitalized, device + ".txt", device + "  .a.b" }) {
            const std::optional<std::string_view> found = reserved_device_name(name);
            ASSERT_TRUE(found) << name;
            EXPECT_EQ(*found, device) << name;
            EXPECT_FALSE(is_portable_name(name)) << name;
        }
    }
}

TEST(StorageKeysPortableName, AcceptsNamesThatOnlyResembleDevices)
{
    for (const std::string name : { "conx", "com", "com10", "lptx", "u-con", "a.con", "con-1",
             " con", "conin", "console.txt" }) {
        EXPECT_FALSE(reserved_device_name(name)) << name;
        EXPECT_TRUE(is_portable_name(name)) << name;
    }
    EXPECT_FALSE(reserved_device_name(""));
}

TEST(StorageKeysPortableName, AcceptsOnlyPrintableCharactersThatWindowsAllows)
{
    const std::string refused = "<>:\"/\\|?*~";
    for (int byte = 0; byte < 256; ++byte) {
        const std::string name = std::string("a") + static_cast<char>(byte) + "b";
        const bool printable = byte >= 0x20 && byte < 0x7f;
        const bool allowed
            = printable && refused.find(static_cast<char>(byte)) == std::string::npos;
        EXPECT_EQ(is_portable_name(name), allowed) << byte;
    }

    for (const std::string name : { "", ".", "..", "a.", "a ", " " }) {
        EXPECT_FALSE(is_portable_name(name)) << '"' << name << '"';
    }

    for (const std::string name : { "bob", ".hidden", " a", "bob.30.1.500.1700000000.0",
             "con.smith@example.com" }) {
        EXPECT_EQ(is_portable_name(name), name != "con.smith@example.com") << name;
    }
}

} // namespace
