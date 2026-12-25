#ifndef ROTS_TYPED_COMMANDS_INPUT_COMMAND_LIST_H
#define ROTS_TYPED_COMMANDS_INPUT_COMMAND_LIST_H

namespace rots::typed_commands {

// The words players type for commands, in command-number order: entry 0 is command 1, which is
// how cmd_info and the CMD_ numbers are indexed. An empty entry is a command number no typed
// word reaches, and the "\n" entry ends the list.
inline constexpr const char* COMMAND_NAMES[] = {
    "north", // 1
    "east",
    "south",
    "west",
    "up",
    "down",
    "enter",
    "exits",
    "flee",
    "get",
    "drink", // 11
    "eat",
    "wear",
    "wield",
    "look",
    "score",
    "say", // 17, do not shift
    "yell",
    "tell",
    "inventory",
    "qui", // 21
    "",
    "kill",
    "insult",
    "help",
    "who",
    "emote",
    "echo",
    "stand",
    "sit",
    "rest", // 31
    "sleep",
    "wake",
    "force",
    "transfer",
    "news",
    "equipment",
    "buy",
    "sell",
    "value",
    "list", // 41
    "drop",
    "goto",
    "weather",
    "read",
    "pour",
    "grab",
    "remove",
    "put",
    "shutdow",
    "save", // 51
    "hit",
    "petitio",
    "give",
    "quit",
    "stat",
    "rank",
    "time",
    "load",
    "purge",
    "shutdown", // 61
    "compare",
    "wiztrack",
    "sing",
    "whisper",
    "cast",
    "at",
    "ask",
    "order",
    "sip",
    "taste", // 71
    "snoop",
    "follow",
    "rent",
    "offer",
    "advance",
    "open",
    "close",
    "lock",
    "unlock",
    "leave", // 81
    "write",
    "hold",
    "hold", // 84, duplicate slot kept for numbering
    "sneak",
    "hide",
    "ambush",
    "pick",
    "behead",
    "bash",
    "rescue", // 91
    "kick",
    "practice",
    "examine",
    "take",
    "info",
    "'",
    "practise",
    "use",
    "where",
    "levels", // 101
    "wizutil",
    ":",
    "wizset",
    "wizlist",
    "consider",
    "group",
    "restore",
    "return",
    "switch",
    "", // 111
    "",
    "users",
    "",
    "afk",
    "wizhelp",
    "credits",
    "petition",
    "pracreset",
    "poofin",
    "poofout", // 121
    "teleport",
    "gecho",
    "wiznet", // Do not shift
    "search",
    "invis",
    "specialize",
    "set",
    "ungroup",
    "pray",
    "wizlock", // 131
    "jig",
    "",
    "hunt",
    "disengage",
    "alias",
    ";", // wiznet shortcut
    "balance",
    "deposit",
    "withdraw",
    "", // 141
    "twohanded",
    "concentrate",
    "dc",
    "butcher",
    "assist",
    "split",
    "gtell",
    "reply",
    "onehanded",
    "knock", // 151
    "map",
    "check",
    "receive",
    "mail",
    "register",
    "vnum",
    "whois",
    "uptime",
    "commands",
    "socials", // 161
    "ban",
    "unban",
    "date",
    "zreset",
    "colour",
    "show",
    "next",
    "handbook",
    "policy",
    "color", // 171
    "manual",
    "findzone",
    "setfree",
    "ride",
    "noshout",
    "dismount",
    "pull",
    "whistle",
    "swing",
    "cls", // 181
    "clear",
    "version",
    "chat",
    "narrate",
    "affections",
    "",
    "page",
    "report",
    "diagnose",
    "reload", // 191
    "syslog",
    "last",
    "slowns",
    "track",
    "whoami",
    "vstat",
    "beep",
    "lose",
    "shape",
    "zone", // 201
    "slay",
    "gather",
    "will",
    "prepare",
    "light",
    "blowout",
    "fame",
    "trash", // Reserved for orc delay
    "tame",
    "calm", // 211
    "fish",
    "recruit",
    "refollow",
    "stalk",
    "cover",
    "lead",
    "exploits",
    "trophy",
    "trap",
    "account", // 221
    "", // 222
    "whoacct",
    "obj2html",
    "delete",
    "world",
    "top",
    "groll",
    "shoot",
    "recover", // 230
    "retrieve",
    "scan",
    "details",
    "bite",
    "rend", // 235
    "maul",
    "mark",
    "blind",
    "bend",
    "windblast", // 240
    "smash",
    "frenzy",
    "stomp",
    "cleave",
    "overrun", // 245
    "defend",
    "renounce",
    "mob2csv",
    "savebench", // 249
    "", // 250, reserved for harness
    "debug",
    "unprotect", // 252
    "vault",
    "gameoptions", // 254
    "restyle", // 255
    "perf", // 256
    "\n"
};

} // namespace rots::typed_commands

#endif // ROTS_TYPED_COMMANDS_INPUT_COMMAND_LIST_H
