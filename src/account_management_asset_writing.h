#ifndef ACCOUNT_MANAGEMENT_ASSET_WRITING_H
#define ACCOUNT_MANAGEMENT_ASSET_WRITING_H

#include "exploits_json.h"
#include "objects_json.h"

#include <string>

// Writes a character's parsed objects and exploits into its account. For the account sources;
// other callers use account_management_assets.h.
namespace account {

// Atomically writes object_data JSON to the canonical path, normalizes link->object_path in
// account.json if it differed, and retires any prior relative object file.
bool write_account_object_json_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const objects_json::ObjectSaveData& object_data, std::string* error_message);

// Validates account/character names and exploits path, ensures directories exist, and
// atomically writes exploit_history JSON.
bool write_account_exploits_json_file(const std::string& root_directory, const std::string& account_name, const std::string& character_name, const exploits_json::ExploitHistoryData& exploit_history, std::string* error_message);

} // namespace account

#endif
