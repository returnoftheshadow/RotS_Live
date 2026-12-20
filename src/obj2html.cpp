// In-game immortal adapter for the shared HTML object catalog exporter.

#include <sys/stat.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string_view>
#include <vector>

#include "comm.h"
#include "db.h"
#include "interpre.h"
#include "obj2html.h"
#include "rots/catalog_exporters/object_catalog.h"
#include "structs.h"
#include "utils.h"

extern struct index_data* obj_index;
extern struct obj_data* obj_proto;
extern int top_of_objt;

namespace {

// Sends regular table progress events to the invoking immortal in the legacy format.
class ImmortalProgress final : public rots::catalog_exporters::CatalogProgress {
public:
    explicit ImmortalProgress(char_data& recipient)
        : caller(recipient)
    {
    }

    void begin_table(std::string_view title) override
    {
        vsend_to_char(&caller, "Constructing object table '%.*s':\n",
            static_cast<int>(title.size()), title.data());
    }

    void row(rots::domain_ids::ObjVnum number, std::size_t position) override
    {
        vsend_to_char(&caller, " %5d", number.value());
        if (position % 10 == 0) {
            vsend_to_char(&caller, "\r\n");
        }
    }

    void end_table(std::string_view title, std::size_t count) override
    {
        vsend_to_char(&caller, "\r\n");
        vsend_to_char(&caller, "\r\nTable '%.*s' created with %zu entries.\r\n",
            static_cast<int>(title.size()), title.data(), count);
    }

private:
    char_data& caller; // Recipient borrowed for this synchronous command.
};

// Buffers progress events until the HTML file is opened and written cleanly.
class BufferedProgress final : public rots::catalog_exporters::CatalogProgress {
public:
    void begin_table(std::string_view title) override
    {
        events.push_back({ Kind::BEGIN, std::string(title), rots::domain_ids::ObjVnum { 0 }, 0 });
    }

    void row(rots::domain_ids::ObjVnum number, std::size_t position) override
    {
        events.push_back({ Kind::ROW, { }, number, position });
    }

    void end_table(std::string_view title, std::size_t count) override
    {
        events.push_back({ Kind::END, std::string(title), rots::domain_ids::ObjVnum { 0 }, count });
    }

    void replay_to(rots::catalog_exporters::CatalogProgress& target) const
    {
        for (const auto& event : events) {
            if (event.kind == Kind::BEGIN) {
                target.begin_table(event.title);
            } else if (event.kind == Kind::ROW) {
                target.row(event.number, event.count_or_pos);
            } else {
                target.end_table(event.title, event.count_or_pos);
            }
        }
    }

private:
    enum class Kind { BEGIN,
        ROW,
        END };
    struct Event {
        Kind kind;
        std::string title;
        rots::domain_ids::ObjVnum number;
        std::size_t count_or_pos;
    };
    std::vector<Event> events;
};

// Projects the live prototype table into normalized definitions for the shared exporter.
std::vector<rots::persistence_dto::WorldObjDef> project_live_objects()
{
    std::vector<rots::persistence_dto::WorldObjDef> definitions;
    if (top_of_objt < 0 || obj_proto == nullptr || obj_index == nullptr) {
        return definitions;
    }
    definitions.reserve(static_cast<std::size_t>(top_of_objt) + 1u);
    for (int index = 0; index <= top_of_objt; ++index) {
        const obj_data& proto = obj_proto[index];
        rots::persistence_dto::WorldObjDef def;
        def.number = rots::domain_ids::ObjVnum { obj_index[index].virt };
        def.short_description = proto.short_description ? proto.short_description : "";
        def.type = GET_ITEM_TYPE(&proto);
        def.flags = proto.obj_flags.extra_flags;
        def.wear = proto.obj_flags.wear_flags;
        static_assert(std::tuple_size_v<decltype(def.values)> == 5,
            "WorldObjDef::values must match obj_flag_data::value[5].");
        for (std::size_t slot = 0; slot < def.values.size(); ++slot) {
            def.values[slot] = proto.obj_flags.value[slot];
        }
        def.weight = proto.obj_flags.weight;
        def.cost = proto.obj_flags.cost;
        def.level = proto.obj_flags.level;
        def.material = proto.obj_flags.material;
        def.skin_base = proto.obj_flags.skin_base;
        static_assert(std::tuple_size_v<decltype(def.affects)> == MAX_OBJ_AFFECT,
            "WorldObjDef::affects must match MAX_OBJ_AFFECT.");
        for (std::size_t slot = 0; slot < def.affects.size(); ++slot) {
            def.affects[slot].location = proto.affected[slot].location;
            def.affects[slot].modifier = proto.affected[slot].modifier;
        }
        definitions.push_back(std::move(def));
    }
    return definitions;
}

FILE* open_game_catalog()
{
    FILE* file = std::fopen("../www/objects.html", "w");
    if (file == nullptr) {
        vmudlog(NRM, "Couldn't open the object dump file: %s.", std::strerror(errno));
        return nullptr;
    }
    // Preserve legacy world-writable mode for the in-game command output.
    chmod("../www/objects.html", S_IRWXU | S_IRWXG | S_IRWXO);
    return file;
}

} // namespace

ACMD(do_obj2html)
{
    const auto selection = rots::catalog_exporters::select_tables(argument ? argument : "");
    if (!selection) {
        vsend_to_char(ch, "Usage: obj2html [ <types> ] [ <subtypes> ] | all\r\n");
        return;
    }
    vsend_to_char(ch, "Found %zu matching types and subtypes.\r\n", selection.value()->matches);

    const auto definitions = project_live_objects();
    std::ostringstream buffer;
    BufferedProgress buffered_progress;
    const auto rendered = rots::catalog_exporters::render_objects(
        definitions, *selection.value(), buffer, &buffered_progress);
    if (!rendered) {
        const auto failure = *rendered.error();
        if (failure.ordinal && *failure.ordinal > 0 && *failure.ordinal <= definitions.size()) {
            vsend_to_char(ch, "Failed to render the HTML dump (object #%d).\r\n",
                definitions[*failure.ordinal - 1].number.value());
        } else {
            vsend_to_char(ch, "Failed to render the HTML dump.\r\n");
        }
        return;
    }

    FILE* file = open_game_catalog();
    if (file == nullptr) {
        vsend_to_char(ch, "Failed to start the HTML dump.\r\n");
        return;
    }

    const std::string html = buffer.str();
    const bool write_ok = html.empty()
        || std::fwrite(html.data(), 1, html.size(), file) == html.size();
    const bool flush_ok = std::fflush(file) == 0;
    const bool close_ok = std::fclose(file) == 0;
    if (!write_ok || !flush_ok || !close_ok) {
        vsend_to_char(ch, "Failed to write the HTML dump.\r\n");
        return;
    }

    ImmortalProgress progress(*ch);
    buffered_progress.replay_to(progress);

    const auto& report = *rendered.value();
    if (!report.problems.empty()) {
        vsend_to_char(ch, "%zu problem object%s listed at the end.\r\n",
            report.problems.size(), report.problems.size() == 1u ? "" : "s");
    }
    vsend_to_char(ch, "Total output: %zu tables and %zu entries.\r\n",
        report.tables, report.entries);
}
