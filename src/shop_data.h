#pragma once

// Number of product and accepted item slots in each shop file.
inline constexpr int MAX_PROD = 5;
inline constexpr int MAX_TRADE = 5;

// Configuration and runtime state for one CircleMUD shop loaded from shop files.
struct shop_data {
    int producing[MAX_PROD]; // Real object indices or negative markers.
    int profit_buy; // Purchase markup.
    int profit_sell; // Sale markdown.
    unsigned char type[MAX_TRADE]; // Accepted item types.
    char* no_such_item1; // Keeper cannot supply the item.
    char* no_such_item2; // Player lacks the item.
    char* missing_cash1; // Keeper cannot afford the item.
    char* missing_cash2; // Player cannot afford the item.
    char* do_not_buy; // Refusal to trade.
    char* message_buy; // Purchase confirmation.
    char* message_sell; // Sale confirmation.
    int temper1; // Reaction to insufficient funds.
    int temper2; // Reaction to attack.
    int keeper; // Mobile index.
    int material; // Accepted material mask, zero for all.
    int in_room; // Trading room number.
    int stock_room; // Stock room, resolved during assignment.
    int open1; // First opening.
    int open2; // Second opening.
    int close1; // First closing.
    int close2; // Second closing.
    int bankAccount; // Gold beyond the till limit.
    char is_open; // Current trading status.
};
