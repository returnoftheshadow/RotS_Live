#ifndef SHOP_DATA_H
#define SHOP_DATA_H

// Number of product and accepted item slots in each shop file.
inline constexpr int MAX_PROD = 5;
inline constexpr int MAX_TRADE = 5;

// Configuration and runtime state for one CircleMUD shop loaded from shop files.
struct shop_data {
    int producing[MAX_PROD]; // Real object indices or negative markers.

    // Percent of an item's cost the player pays, and the percent the keeper pays.
    int profit_buy;
    int profit_sell;

    unsigned char type[MAX_TRADE]; // Accepted item types.
    char* no_such_item1; // Keeper cannot supply the item.
    char* no_such_item2; // Player lacks the item.
    char* missing_cash1; // Keeper cannot afford the item.
    char* missing_cash2; // Player cannot afford the item.
    char* do_not_buy; // Keeper does not buy that kind of item.
    char* message_buy; // Purchase confirmation.
    char* message_sell; // Sale confirmation.
    int temper1; // Reaction when the player cannot pay; 1 makes the keeper emote.
    int temper2; // Authored reaction to attack; loaded but never read.
    int keeper; // Mobile index.
    int material; // Accepted material mask, zero for all.
    int in_room; // Trading room number.
    int stock_room; // Stock room, resolved during assignment.

    // Game hours the shop opens and closes, for up to two periods a day.
    int open1;
    int open2;
    int close1;
    int close2;

    int bankAccount; // Copper set aside when a purchase leaves the keeper with more than 15000.
    char is_open; // Nonzero while the shop is trading.
};

#endif
