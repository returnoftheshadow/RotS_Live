bool migrate_legacy_character_by_name(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long migrated_at, CharacterMigrationData* migration, std::string* error_message)
{
    std::string player_file_path;
    if (!resolve_legacy_player_file_path(root_directory, character_name, &player_file_path, error_message))
        return false;

    std::string stale_flat_player_file_path;
    const std::string canonical_player_file_path = legacy_player_file_path(root_directory, character_name);
    if (player_file_path != canonical_player_file_path && path_exists(canonical_player_file_path))
        stale_flat_player_file_path = canonical_player_file_path;

    return migrate_legacy_character_files_internal(root_directory, account_name, character_name,
        player_file_path,
        stale_flat_player_file_path,
        legacy_object_file_path(root_directory, character_name),
        legacy_exploits_file_path(root_directory, character_name),
        migrated_at, migration, error_message);
}

bool ensure_character_migration(const std::string& root_directory, const std::string& account_name, const std::string& character_name, long migrated_at, CharacterMigrationData* migration, std::string* error_message)
{
    bool account_character_exists = false;
    if (!inspect_account_character_file(root_directory, account_name, character_name, &account_character_exists, error_message))
        return false;
    if (account_character_exists)
        return true;

    return migrate_legacy_character_by_name(root_directory, account_name, character_name, migrated_at, migration, error_message);
}

