#include "../db.h"
#include "../handler.h"
#include "../obj2html.h"
#include "../object_skins.h"
#include "../object_text.h"
#include "../spells.h"
#include "../structs.h"
#include "../utils.h"
#include "fixtures/obj2html/catalog_html.h"
#include "object_text_test_support.h"
#include "rots/catalog_exporters/object_catalog.h"
#include "scoped_global.h"
#include "temporary_working_directory.h"
#include "test_cleanup.h"

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

ACMD(do_obj2html);
void clear_object(struct obj_data* obj);
void name_to_drinkcon(struct obj_data* obj, int type);
void name_from_drinkcon(struct obj_data* obj);

extern struct index_data* obj_index;
extern struct obj_data* obj_proto;
extern int top_of_objt;
extern char* apply_types[];
extern char* object_materials[];
extern int num_of_object_materials;
extern char* dirs[];
extern struct attack_hit_type attack_hit_text[];
int weapon_hit_type(int);

namespace {
using SelectionResult = rots::outcome::Outcome<rots::catalog_exporters::CatalogSelection, rots::catalog_exporters::CatalogFailure>;
const int kBase = 4512, kSkinOwn = 4513, kSkin = 4514, kKey = 4600, kKeySkin = 4601;
}

class ObjectSkins : public ::testing::Test {
protected:
    void SetUp() override
    {
        m_saved_index = obj_index;
        m_saved_proto = obj_proto;
        m_saved_top = top_of_objt;
        const int vnums[5] = { kBase, kSkinOwn, kSkin, kKey, kKeySkin };
        for (int i = 0; i < 5; ++i) {
            m_index[i].virt = vnums[i];
            clear_object(&m_proto[i]);
            m_proto[i].item_number = i;
            m_proto[i].short_description = m_text[i];
            snprintf(m_text[i], sizeof(m_text[i]), "text %d", vnums[i]);
        }
        obj_data& base = m_proto[0];
        base.obj_flags.type_flag = ITEM_WEAPON;
        base.obj_flags.cost = 100;
        base.obj_flags.material = 4;
        base.obj_flags.weight = 5;
        base.obj_flags.value[0] = 7;
        base.obj_flags.value[3] = 2;
        base.obj_flags.version = 3;
        base.affected[0].location = APPLY_OB;
        base.affected[0].modifier = 2;
        m_proto[1].obj_flags.skin_base = kBase;
        m_proto[1].obj_flags.skin_own = SKIN_OWN_COST;
        m_proto[1].obj_flags.cost = 250;
        m_proto[2].obj_flags.skin_base = kBase;
        m_proto[3].obj_flags.type_flag = ITEM_KEY;
        m_proto[4].obj_flags.skin_base = kKey;
        m_proto[4].obj_flags.weight = 1;
        obj_index = m_index;
        obj_proto = m_proto;
        top_of_objt = 4;
        share_prototype_texts();
        clear_char(&m_ch, MOB_VOID);
    }
    void TearDown() override
    {
        for (int slot = 0; slot < MAX_WEAR; ++slot)
            if (m_ch.equipment[slot])
                extract_obj(m_ch.equipment[slot]);
        while (m_ch.carrying)
            extract_obj(m_ch.carrying);
        for (obj_data* obj : m_loose)
            extract_obj(obj);
        obj_index = m_saved_index;
        obj_proto = m_saved_proto;
        top_of_objt = m_saved_top;
        release_cleared_character(&m_ch);
    }
    int rn(int vnum) { return real_object(vnum); }
    /* Gives each prototype a shared text holding what its fields show now; for a test that changed
     * them. */
    void share_prototype_texts()
    {
        for (obj_data& prototype : m_proto)
            make_text_shared(prototype);
    }
    /* A live copy, the way the game loads one. */
    obj_data* load(int vnum) { return read_object(rn(vnum), REAL); }

    char_data m_ch {};
    std::vector<obj_data*> m_loose; /* live copies on no character, extracted in TearDown */

    index_data m_index[5] {};
    obj_data m_proto[5] {};
    char m_text[5][32] {};
    index_data* m_saved_index;
    obj_data* m_saved_proto;
    int m_saved_top;
};

TEST_F(ObjectSkins, CopyTakesEveryStatButText)
{
    obj_data& skin = m_proto[2];
    const char* text = skin.short_description;
    copy_skin_stats_from_base(skin, m_proto[0]);
    EXPECT_EQ(skin.obj_flags.value[0], 7);
    EXPECT_EQ(skin.obj_flags.value[3], 2);
    EXPECT_EQ(skin.obj_flags.weight, 5);
    EXPECT_EQ(skin.affected[0].location, APPLY_OB);
    EXPECT_EQ(skin.affected[0].modifier, 2);
    EXPECT_EQ(skin.obj_flags.version, 3);
    EXPECT_EQ(skin.obj_flags.cost, 100);
    EXPECT_EQ(skin.obj_flags.material, 4);
    EXPECT_EQ(skin.obj_flags.type_flag, ITEM_WEAPON);
    EXPECT_EQ(skin.short_description, text);
    EXPECT_EQ(skin.obj_flags.skin_base, kBase);
}

TEST_F(ObjectSkins, OwnCostAndMaterialSurviveCopy)
{
    obj_data& skin = m_proto[1];
    copy_skin_stats_from_base(skin, m_proto[0]);
    EXPECT_EQ(skin.obj_flags.cost, 250);
    EXPECT_EQ(skin.obj_flags.material, 4);
    skin.obj_flags.skin_own |= SKIN_OWN_MATERIAL;
    skin.obj_flags.material = 1;
    copy_skin_stats_from_base(skin, m_proto[0]);
    EXPECT_EQ(skin.obj_flags.material, 1);
    EXPECT_EQ(skin.obj_flags.skin_own, SKIN_OWN_COST | SKIN_OWN_MATERIAL);
}

TEST_F(ObjectSkins, BaseProblems)
{
    EXPECT_EQ(skin_base_problem(kSkin, kBase), "");
    EXPECT_EQ(skin_base_problem(kKeySkin, kKey), "base obj 4600 is a key");
    EXPECT_EQ(skin_base_problem(kSkin, 9999), "base obj 9999 not found");
    EXPECT_EQ(skin_base_problem(kSkin, kSkinOwn), "base obj 4513 is a skin of obj 4512");
    EXPECT_EQ(skin_base_problem(kBase, kBase), "an object can't be its own base");
    m_proto[3].obj_flags.type_flag = ITEM_NOTE;
    EXPECT_EQ(skin_base_problem(kKeySkin, kKey), "base obj 4600 is a note");
    EXPECT_EQ(check_skin_base(kKeySkin, kKey), skin_base_rule::base_is_note);
}

TEST_F(ObjectSkins, BootPassDemotesBadSkins)
{
    apply_object_skins();
    EXPECT_EQ(m_proto[4].obj_flags.skin_base, 0);
    EXPECT_EQ(m_proto[4].obj_flags.weight, 1);
    EXPECT_EQ(m_proto[1].obj_flags.skin_base, kBase);
    EXPECT_EQ(m_proto[1].obj_flags.weight, 5);
    EXPECT_EQ(m_proto[1].obj_flags.cost, 250);
    EXPECT_EQ(m_proto[2].obj_flags.weight, 5);
    EXPECT_EQ(m_proto[2].obj_flags.cost, 100);
    EXPECT_EQ(m_proto[2].obj_flags.version, 3);
}

TEST_F(ObjectSkins, FamilyAndList)
{
    EXPECT_EQ(skin_family_rnum(rn(kSkinOwn)), rn(kBase));
    EXPECT_EQ(skin_family_rnum(rn(kSkin)), rn(kBase));
    EXPECT_EQ(skin_family_rnum(rn(kKey)), rn(kKey));
    EXPECT_EQ(skin_family_rnum(-1), -1);
    std::vector<int> expect { rn(kSkinOwn), rn(kSkin) };
    EXPECT_EQ(skin_rnums_of(rn(kBase)), expect);
}

TEST_F(ObjectSkins, RefreshSkinsOfBase)
{
    m_proto[0].obj_flags.weight = 9;
    refresh_skins_of_base(rn(kBase));
    EXPECT_EQ(m_proto[1].obj_flags.weight, 9);
    EXPECT_EQ(m_proto[2].obj_flags.weight, 9);
}

TEST_F(ObjectSkins, RefreshSkipsInvalidSkin)
{
    m_proto[3].obj_flags.weight = 9;
    m_proto[3].obj_flags.value[0] = 42;
    refresh_skins_of_base(rn(kKey));
    EXPECT_EQ(m_proto[4].obj_flags.weight, 1) << "a key's stats never reach a skin";
    EXPECT_EQ(m_proto[4].obj_flags.value[0], 0);
    EXPECT_EQ(m_proto[4].obj_flags.type_flag, 0);
}

TEST_F(ObjectSkins, LevelLineReader)
{
    FILE* f = tmpfile();
    ASSERT_NE(f, nullptr);
    std::fputs("\n\r12 0 4 0 3 4512 1\n\rE\n5 0 1 0\n\r#4600\n7 1 2 3 4\n\r#1\n", f);
    std::rewind(f);
    int nums[7];
    char tok[64];

    EXPECT_EQ(read_object_level_line(f, nums), 7);
    const int want7[7] = { 12, 0, 4, 0, 3, 4512, 1 };
    for (int i = 0; i < 7; i++)
        EXPECT_EQ(nums[i], want7[i]);
    ASSERT_EQ(std::fscanf(f, " %63s", tok), 1);
    EXPECT_STREQ(tok, "E");

    EXPECT_EQ(read_object_level_line(f, nums), 4);
    EXPECT_EQ(nums[3], 0);
    EXPECT_EQ(nums[4], 0);
    EXPECT_EQ(nums[5], 0);
    EXPECT_EQ(nums[6], 0);
    ASSERT_EQ(std::fscanf(f, " %63s", tok), 1);
    EXPECT_STREQ(tok, "#4600");

    EXPECT_EQ(read_object_level_line(f, nums), 5);
    EXPECT_EQ(nums[4], 4);
    EXPECT_EQ(nums[5], 0);
    ASSERT_EQ(std::fscanf(f, " %63s", tok), 1);
    EXPECT_STREQ(tok, "#1");
    std::fclose(f);
}

/* ---- restyle_object: change a live copy, in place, into another look of its family ---- */

TEST_F(ObjectSkins, RestyleInInventoryKeepsPosition)
{
    apply_object_skins();
    obj_data* a = load(kKey);
    obj_data* sword = load(kBase);
    obj_data* b = load(kKey);
    obj_to_char(b, &m_ch);
    obj_to_char(sword, &m_ch);
    obj_to_char(a, &m_ch); /* carrying is [a, sword, b] */
    int weight = IS_CARRYING_W(&m_ch);
    int count = IS_CARRYING_N(&m_ch);

    obj_data* n = nullptr;
    ASSERT_EQ(restyle_object(sword, rn(kSkin), &n), restyle_result::ok);
    ASSERT_NE(n, nullptr);
    EXPECT_EQ(n->item_number, rn(kSkin));
    EXPECT_EQ(n->short_description, m_proto[2].short_description);
    EXPECT_EQ(m_ch.carrying, a);
    EXPECT_EQ(a->next_content, n);
    EXPECT_EQ(n->next_content, b);
    EXPECT_EQ(b->next_content, nullptr);
    EXPECT_EQ(n->carried_by, &m_ch);
    EXPECT_EQ(n->in_room, NOWHERE);
    EXPECT_EQ(n->in_obj, nullptr);
    EXPECT_EQ(IS_CARRYING_W(&m_ch), weight);
    EXPECT_EQ(IS_CARRYING_N(&m_ch), count);
}

TEST_F(ObjectSkins, RestyleWornKeepsSlotAndStats)
{
    apply_object_skins();
    obj_data* sword = load(kBase);
    /* the attack-speed sums divide by these */
    m_ch.abilities.str = m_ch.tmpabilities.str = m_ch.constabilities.str = 20;
    m_ch.abilities.dex = m_ch.tmpabilities.dex = m_ch.constabilities.dex = 20;
    equip_char(&m_ch, sword, WIELD);
    int ob = GET_OB(&m_ch);
    int weight = IS_CARRYING_W(&m_ch);
    int worn = GET_WORN_WEIGHT(&m_ch);

    obj_data* n = nullptr;
    ASSERT_EQ(restyle_object(sword, rn(kSkinOwn), &n), restyle_result::ok);
    EXPECT_EQ(m_ch.equipment[WIELD], n);
    EXPECT_EQ(n->carried_by, &m_ch);
    EXPECT_EQ(m_ch.carrying, nullptr) << "a worn object is not in the inventory";
    EXPECT_EQ(n->obj_flags.value[0], 7);
    EXPECT_EQ(n->affected[0].location, APPLY_OB);
    EXPECT_EQ(n->affected[0].modifier, 2);
    EXPECT_EQ(GET_OB(&m_ch), ob);
    EXPECT_EQ(IS_CARRYING_W(&m_ch), weight);
    EXPECT_EQ(GET_WORN_WEIGHT(&m_ch), worn);
}

TEST_F(ObjectSkins, RestyleKeepsStateTakesCostMaterial)
{
    apply_object_skins();
    obj_data* sword = load(kBase);
    sword->enchants[0].type = ENCHANT_OB;
    sword->enchants[0].align = ENCHANT_ALIGN_GOOD;
    sword->enchants[0].amount = 3;
    sword->affected[0].modifier = 5;
    SET_BIT(sword->obj_flags.extra_flags, ITEM_BROKEN);
    sword->obj_flags.timer = 17;
    sword->obj_flags.material = 9;
    sword->loaded_by = 42;
    sword->owner = 7;
    sword->touched = 1;

    obj_data* n = nullptr;
    ASSERT_EQ(restyle_object(sword, rn(kSkinOwn), &n), restyle_result::ok);
    m_loose.push_back(n);
    EXPECT_EQ(n->enchants[0].type, ENCHANT_OB);
    EXPECT_EQ(n->enchants[0].align, ENCHANT_ALIGN_GOOD);
    EXPECT_EQ(n->enchants[0].amount, 3);
    EXPECT_EQ(n->affected[0].modifier, 5);
    EXPECT_TRUE(IS_SET(n->obj_flags.extra_flags, ITEM_BROKEN));
    EXPECT_EQ(n->obj_flags.timer, 17);
    EXPECT_EQ(n->loaded_by, 42);
    EXPECT_EQ(n->owner, 7);
    EXPECT_EQ(n->touched, 1);
    EXPECT_EQ(n->obj_flags.cost, 250) << "4513 keeps its own cost";
    EXPECT_EQ(n->obj_flags.material, 4) << "material comes from the target prototype";
    EXPECT_EQ(n->obj_flags.skin_base, kBase);
    EXPECT_EQ(n->obj_flags.skin_own, SKIN_OWN_COST);
    EXPECT_EQ(n->in_room, NOWHERE);
    EXPECT_EQ(n->carried_by, nullptr);
    EXPECT_EQ(n->in_obj, nullptr);

    /* and back to the base: the base's cost again */
    obj_data* back = nullptr;
    ASSERT_EQ(restyle_object(n, rn(kBase), &back), restyle_result::ok);
    m_loose.back() = back;
    EXPECT_EQ(back->obj_flags.cost, 100);
    EXPECT_EQ(back->obj_flags.skin_base, 0);
    EXPECT_EQ(back->obj_flags.skin_own, 0);
    EXPECT_EQ(back->enchants[0].amount, 3);
}

TEST_F(ObjectSkins, RestyleMovesContents)
{
    apply_object_skins();
    obj_data* bag = load(kBase);
    obj_data* c1 = load(kKey);
    obj_data* c2 = load(kKey);
    obj_to_obj(c1, bag, FALSE);
    obj_to_obj(c2, bag, FALSE); /* contains is [c2, c1] */
    EXPECT_EQ(obj_index[rn(kBase)].number, 1);
    EXPECT_EQ(obj_index[rn(kSkin)].number, 0);

    obj_data* n = nullptr;
    ASSERT_EQ(restyle_object(bag, rn(kSkin), &n), restyle_result::ok);
    m_loose.push_back(n);
    EXPECT_EQ(n->contains, c2);
    EXPECT_EQ(c2->next_content, c1);
    EXPECT_EQ(c1->next_content, nullptr);
    EXPECT_EQ(c1->in_obj, n);
    EXPECT_EQ(c2->in_obj, n);
    EXPECT_EQ(obj_index[rn(kBase)].number, 0);
    EXPECT_EQ(obj_index[rn(kSkin)].number, 1);
    EXPECT_EQ(obj_index[rn(kKey)].number, 2) << "the contents are not reloaded";
}

TEST_F(ObjectSkins, RestyleInsideContainerKeepsPosition)
{
    apply_object_skins();
    obj_data* bag = load(kKey);
    obj_data* a = load(kKey);
    obj_data* sword = load(kBase);
    obj_data* b = load(kKey);
    obj_to_obj(b, bag, FALSE);
    obj_to_obj(sword, bag, FALSE);
    obj_to_obj(a, bag, FALSE); /* contains is [a, sword, b] */
    m_loose.push_back(bag);

    obj_data* n = nullptr;
    ASSERT_EQ(restyle_object(sword, rn(kSkin), &n), restyle_result::ok);
    EXPECT_EQ(bag->contains, a);
    EXPECT_EQ(a->next_content, n);
    EXPECT_EQ(n->next_content, b);
    EXPECT_EQ(n->in_obj, bag);
    EXPECT_EQ(n->carried_by, nullptr);
    EXPECT_EQ(n->in_room, NOWHERE);
}

TEST_F(ObjectSkins, RestyleRefusals)
{
    apply_object_skins();
    obj_data* sword = load(kBase);
    obj_to_char(sword, &m_ch);
    obj_data sentinel;
    obj_data* out = &sentinel;

    EXPECT_EQ(restyle_object(sword, -1, &out), restyle_result::no_such_object);
    EXPECT_EQ(restyle_object(sword, top_of_objt + 1, &out), restyle_result::no_such_object);
    EXPECT_EQ(restyle_object(sword, rn(kBase), &out), restyle_result::same_object);
    EXPECT_EQ(restyle_object(sword, rn(kKey), &out), restyle_result::not_same_family);
    EXPECT_EQ(restyle_object(sword, rn(kKeySkin), &out), restyle_result::not_same_family)
        << "a skin of a key is not a skin";

    obj_data loose;
    clear_object(&loose);
    EXPECT_EQ(restyle_object(&loose, rn(kSkin), &out), restyle_result::not_a_prototype);

    EXPECT_EQ(out, &sentinel);
    EXPECT_EQ(m_ch.carrying, sword);
    EXPECT_EQ(sword->next_content, nullptr);
    EXPECT_EQ(sword->carried_by, &m_ch);
    EXPECT_EQ(sword->item_number, rn(kBase));
    EXPECT_EQ(obj_index[rn(kBase)].number, 1);
    EXPECT_EQ(obj_index[rn(kSkin)].number, 0);
    EXPECT_EQ(obj_index[rn(kKeySkin)].number, 0);
}

/* Object triggers keep using their object after the script ran, so a restyle changes the object
 * where it is instead of swapping in a new one. */
TEST_F(ObjectSkins, RestyleKeepsTheSameObject)
{
    apply_object_skins();
    obj_data* sword = load(kBase);
    obj_to_char(sword, &m_ch);

    obj_data* n = nullptr;
    ASSERT_EQ(restyle_object(sword, rn(kSkin), &n), restyle_result::ok);
    EXPECT_EQ(n, sword);
    EXPECT_EQ(sword->item_number, rn(kSkin));
    EXPECT_EQ(sword->short_description, m_proto[2].short_description);
    EXPECT_EQ(m_ch.carrying, sword);
    EXPECT_EQ(obj_index[rn(kBase)].number, 0);
    EXPECT_EQ(obj_index[rn(kSkin)].number, 1);
}

/* The copy shares the target prototype's whole text afterwards. */
TEST_F(ObjectSkins, RestyleTakesAllTextOfTarget)
{
    const char* const names[2] = { "sword long", "blade" };
    const char* const descriptions[2] = { "lies", "rests" };
    const char* const actions[2] = { "act a", "act b" };
    for (int i = 0; i < 2; i++) {
        obj_data& p = m_proto[i == 0 ? 0 : 2];
        object_text::fields text = object_text_fields_of(p);
        text.name = names[i];
        text.description = descriptions[i];
        text.action_description = actions[i];
        text.extra_descriptions.push_back({ names[i], descriptions[i] });
        p.set_text(create_object_text(std::move(text)));
    }
    apply_object_skins();
    obj_data* sword = load(kBase);
    obj_to_char(sword, &m_ch);

    obj_data* n = nullptr;
    ASSERT_EQ(restyle_object(sword, rn(kSkin), &n), restyle_result::ok);
    EXPECT_EQ(sword->name, m_proto[2].name);
    EXPECT_EQ(sword->short_description, m_proto[2].short_description);
    EXPECT_EQ(sword->description, m_proto[2].description);
    EXPECT_EQ(sword->action_description, m_proto[2].action_description);
    EXPECT_EQ(sword->ex_description, m_proto[2].ex_description);
    EXPECT_EQ(sword->shared_text(), m_proto[2].shared_text());
}

/* A filled drink container's name starts with its liquid ("water flask"): the new name keeps the
 * liquid word, so emptying it later strips the liquid, not a real keyword. */
TEST_F(ObjectSkins, RestyleFilledDrinkKeepsLiquidWord)
{
    static char flask[] = "flask", jug[] = "jug clay";
    m_proto[0].obj_flags.type_flag = ITEM_DRINKCON;
    m_proto[0].obj_flags.value[0] = 10;
    m_proto[0].name = flask;
    m_proto[2].name = jug;
    share_prototype_texts();
    apply_object_skins();
    obj_data* drink = load(kBase);
    obj_to_char(drink, &m_ch);
    name_to_drinkcon(drink, 0);
    drink->obj_flags.value[1] = 5;
    ASSERT_STREQ(drink->name, "water flask");

    obj_data* n = nullptr;
    ASSERT_EQ(restyle_object(drink, rn(kSkin), &n), restyle_result::ok);
    EXPECT_STREQ(drink->name, "water jug clay");
    EXPECT_NE(drink->shared_text(), m_proto[2].shared_text()) << "the liquid name is the copy's own";
    EXPECT_STREQ(drink->short_description, m_proto[2].short_description);

    name_from_drinkcon(drink);
    EXPECT_STREQ(drink->name, "jug clay");
}

/* An emptied container (the liquid word stripped off) of an empty prototype takes the target's
 * name as it is. */
TEST_F(ObjectSkins, RestyleEmptiedDrinkTakesTargetName)
{
    static char flask[] = "flask", jug[] = "jug clay";
    m_proto[0].obj_flags.type_flag = ITEM_DRINKCON;
    m_proto[0].name = flask;
    m_proto[2].name = jug;
    share_prototype_texts();
    apply_object_skins();
    obj_data* drink = load(kBase);
    obj_to_char(drink, &m_ch);
    name_to_drinkcon(drink, 0);
    name_from_drinkcon(drink);
    ASSERT_NE(drink->name, m_proto[0].name);

    obj_data* n = nullptr;
    ASSERT_EQ(restyle_object(drink, rn(kSkin), &n), restyle_result::ok);
    EXPECT_EQ(drink->name, m_proto[2].name);
    EXPECT_EQ(drink->shared_text(), m_proto[2].shared_text()) << "the target's text is shared";
}

/* Prototypes that start full have the liquid as their first name word ("water flask leather").
 * The target's liquid word is dropped and the copy's own liquid goes in front only when the copy
 * is full, the way filling and emptying build the name. */
TEST_F(ObjectSkins, RestyleDrinkFromFullPrototypes)
{
    static char flask[] = "water flask leather", jug[] = "water jug clay";
    m_proto[0].obj_flags.type_flag = ITEM_DRINKCON;
    m_proto[0].obj_flags.value[0] = 10;
    m_proto[0].obj_flags.value[1] = 10;
    m_proto[0].name = flask;
    m_proto[2].name = jug;
    share_prototype_texts();
    apply_object_skins();
    obj_data* n = nullptr;

    obj_data* full = load(kBase); /* still the prototype's water */
    obj_to_char(full, &m_ch);
    ASSERT_EQ(restyle_object(full, rn(kSkin), &n), restyle_result::ok);
    EXPECT_STREQ(full->name, "water jug clay");

    obj_data* empty = load(kBase);
    obj_to_char(empty, &m_ch);
    name_from_drinkcon(empty);
    empty->obj_flags.value[1] = 0;
    ASSERT_STREQ(empty->name, "flask leather");
    ASSERT_EQ(restyle_object(empty, rn(kSkin), &n), restyle_result::ok);
    EXPECT_STREQ(empty->name, "jug clay");

    obj_data* wine = load(kBase);
    obj_to_char(wine, &m_ch);
    name_from_drinkcon(wine);
    name_to_drinkcon(wine, 2);
    wine->obj_flags.value[2] = 2;
    ASSERT_STREQ(wine->name, "wine flask leather");
    ASSERT_EQ(restyle_object(wine, rn(kSkin), &n), restyle_result::ok);
    EXPECT_STREQ(wine->name, "wine jug clay");
    name_from_drinkcon(wine);
    EXPECT_STREQ(wine->name, "jug clay");
}

/* Filling and emptying a copy over and over gives it a text of its own each time and leaves the
 * text its prototype shows alone. */
TEST_F(ObjectSkins, DrinkNameCyclesLeaveThePrototypesTextAlone)
{
    static char flask[] = "flask";
    m_proto[0].obj_flags.type_flag = ITEM_DRINKCON;
    m_proto[0].name = flask;
    share_prototype_texts();
    const std::shared_ptr<const object_text> prototype_text = m_proto[0].shared_text();
    obj_data* drink = load(kBase);
    obj_to_char(drink, &m_ch);
    EXPECT_EQ(drink->shared_text(), prototype_text);

    const int fill_cycles = 3;
    for (int cycle = 0; cycle < fill_cycles; ++cycle) {
        name_to_drinkcon(drink, LIQ_WATER);
        EXPECT_STREQ(drink->name, "water flask");
        EXPECT_NE(drink->shared_text(), prototype_text);
        name_from_drinkcon(drink);
        EXPECT_STREQ(drink->name, "flask");
        EXPECT_EQ(drink->shared_text().use_count(), 1) << "no other object shows the copy's text";
    }
    EXPECT_EQ(m_proto[0].shared_text(), prototype_text);
    EXPECT_STREQ(m_proto[0].name, "flask");
}

/* Filling and emptying change only the name: the copy keeps the rest of the text it showed. */
TEST_F(ObjectSkins, DrinkNameCyclesKeepTheRestOfTheText)
{
    object_text::fields text;
    text.name = "flask";
    text.short_description = "a leather flask";
    text.description = "A leather flask lies here.";
    text.action_description = "It smells of ale.";
    text.extra_descriptions.push_back({ "stitching", "The stitching is frayed." });
    text.extra_descriptions.push_back({ "strap", "The strap is worn." });
    m_proto[0].obj_flags.type_flag = ITEM_DRINKCON;
    m_proto[0].set_text(create_object_text(std::move(text)));
    obj_data* drink = load(kBase);
    obj_to_char(drink, &m_ch);

    const auto expect_rest_of_text_kept = [drink]() -> void {
        EXPECT_STREQ(drink->short_description, "a leather flask");
        EXPECT_STREQ(drink->description, "A leather flask lies here.");
        EXPECT_STREQ(drink->action_description, "It smells of ale.");
        ASSERT_NE(drink->ex_description, nullptr);
        EXPECT_STREQ(drink->ex_description->keyword, "stitching");
        EXPECT_STREQ(drink->ex_description->description, "The stitching is frayed.");
        ASSERT_NE(drink->ex_description->next, nullptr);
        EXPECT_STREQ(drink->ex_description->next->keyword, "strap");
    };

    name_to_drinkcon(drink, LIQ_WATER);
    EXPECT_STREQ(drink->name, "water flask");
    expect_rest_of_text_kept();

    name_from_drinkcon(drink);
    EXPECT_STREQ(drink->name, "flask");
    expect_rest_of_text_kept();
}

/* Copies made before an implement share the prototype's old text: restyling one leaves the other
 * showing it, and the text goes with that last copy. */
TEST_F(ObjectSkins, RestyleLeavesTheOldTextToOtherCopies)
{
    apply_object_skins();
    obj_data* sword = load(kBase);
    obj_data* other = load(kBase);
    obj_to_char(sword, &m_ch);
    obj_to_char(other, &m_ch);
    const std::weak_ptr<const object_text> old_text = m_proto[0].shared_text();
    object_text::fields implemented = object_text_fields_of(m_proto[0]);
    implemented.short_description = "a new sword";
    m_proto[0].set_text(create_object_text(std::move(implemented)));

    obj_data* n = nullptr;
    ASSERT_EQ(restyle_object(sword, rn(kSkin), &n), restyle_result::ok);
    EXPECT_EQ(sword->shared_text(), m_proto[2].shared_text());
    EXPECT_EQ(other->shared_text(), old_text.lock());
    EXPECT_STREQ(other->short_description, "text 4512");

    extract_obj(other);
    EXPECT_TRUE(old_text.expired()) << "the restyled copy let go of it too";
}

TEST_F(ObjectSkins, LevelLineReaderLeavesNonNumericLine)
{
    const char* streams[] = { "\n\r#2310\nfoo~\n", "\n\rE\nkw~\n" };
    const char* tokens[] = { "#2310", "E" };
    for (int i = 0; i < 2; i++) {
        FILE* f = tmpfile();
        ASSERT_NE(f, nullptr);
        std::fputs(streams[i], f);
        std::rewind(f);
        int nums[7] = { 9, 9, 9, 9, 9, 9, 9 };
        char tok[64];
        EXPECT_EQ(read_object_level_line(f, nums), 0);
        for (int n : nums)
            EXPECT_EQ(n, 0);
        ASSERT_EQ(std::fscanf(f, " %63s", tok), 1);
        EXPECT_STREQ(tok, tokens[i]);
        std::fclose(f);
    }
}

namespace {
rots::persistence_dto::WorldObjDef to_world_obj_def(const obj_data& proto, int vnum)
{
    rots::persistence_dto::WorldObjDef def;
    def.number = rots::domain_ids::ObjVnum { vnum };
    def.short_description = proto.short_description ? proto.short_description : "";
    def.type = GET_ITEM_TYPE(&proto);
    def.flags = proto.obj_flags.extra_flags;
    def.wear = proto.obj_flags.wear_flags;
    for (std::size_t slot = 0; slot < def.values.size(); ++slot) {
        def.values[slot] = proto.obj_flags.value[slot];
    }
    def.weight = proto.obj_flags.weight;
    def.cost = proto.obj_flags.cost;
    def.level = proto.obj_flags.level;
    def.material = proto.obj_flags.material;
    def.skin_base = proto.obj_flags.skin_base;
    for (std::size_t slot = 0; slot < def.affects.size() && slot < MAX_OBJ_AFFECT; ++slot) {
        def.affects[slot].location = proto.affected[slot].location;
        def.affects[slot].modifier = proto.affected[slot].modifier;
    }
    return def;
}

std::string row_for_vnum(std::string_view html, int vnum)
{
    const std::string needle = "<TD> " + std::to_string(vnum) + " </TD>";
    const std::size_t hit = html.find(needle);
    if (hit == std::string_view::npos) {
        return { };
    }
    const std::size_t start = html.rfind("<TR", hit);
    const std::size_t end = html.find("</TR>", hit);
    if (start == std::string_view::npos || end == std::string_view::npos) {
        return { };
    }
    return std::string(html.substr(start, end + 5 - start));
}
}

/* obj2html writes a skin as a row under its parent. Only the cells a skin can set are filled:
 * vnum, name (with the parent's vnum), cost and material; the parent's stats stay blank. */
TEST_F(ObjectSkins, Obj2htmlSkinRowFillsOnlySkinCells)
{
    extern char* object_materials[];
    copy_skin_stats_from_base(m_proto[1], m_proto[0]);
    copy_skin_stats_from_base(m_proto[2], m_proto[0]);
    const std::vector<rots::persistence_dto::WorldObjDef> items {
        to_world_obj_def(m_proto[0], m_index[0].virt),
        to_world_obj_def(m_proto[1], m_index[1].virt),
        to_world_obj_def(m_proto[2], m_index[2].virt),
    };
    const SelectionResult selection = rots::catalog_exporters::select_tables("weapon");
    ASSERT_TRUE(selection);
    std::ostringstream html;
    const rots::outcome::Outcome<rots::catalog_exporters::CatalogReport, rots::catalog_exporters::CatalogFailure> report = rots::catalog_exporters::render_objects(
        items, *selection.value(), html, nullptr);
    ASSERT_TRUE(report);
    for (int i = 1; i <= 2; i++) {
        const std::string row = row_for_vnum(html.str(), m_index[i].virt);
        ASSERT_FALSE(row.empty()) << html.str();
        char want[128];
        snprintf(want, sizeof want, "<TD ALIGN=LEFT> &nbsp;&nbsp;- text %d <I>(#%d)</I> </TD>", m_index[i].virt, kBase);
        EXPECT_NE(row.find(want), std::string::npos) << row;
        snprintf(want, sizeof want, "<TD> %d </TD>", m_proto[i].obj_flags.cost);
        EXPECT_NE(row.find(want), std::string::npos) << row;
        snprintf(want, sizeof want, "<TD> %s </TD>", object_materials[4]);
        EXPECT_NE(row.find(want), std::string::npos) << row;
        EXPECT_EQ(row.find("<TD> 5 </TD>"), std::string::npos) << row; /* parent's weight */
        EXPECT_EQ(row.find("<TD> 7 </TD>"), std::string::npos) << row; /* parent's OB */
        EXPECT_EQ(row.find("+2"), std::string::npos) << row; /* parent's affection */
        /* vnum, name, 5 weapon cells, weight, cost, level, material, affections */
        size_t cells = 0;
        for (size_t at = row.find("<TD"); at != std::string::npos; at = row.find("<TD", at + 1))
            ++cells;
        EXPECT_EQ(cells, 12u) << row;
    }
}

/* A keyring skin's row has as many cells as its parent's keyring row (one type cell, its
 * capacity), so the columns of the keyring table line up. */
TEST_F(ObjectSkins, Obj2htmlKeyringSkinRowMatchesParentRowCells)
{
    m_proto[0].obj_flags.type_flag = ITEM_KEYRING;
    m_proto[0].obj_flags.value[0] = 500;
    copy_skin_stats_from_base(m_proto[1], m_proto[0]);
    m_proto[1].obj_flags.type_flag = ITEM_KEYRING;
    auto cells = [](const std::string& row) {
        size_t n = 0;
        for (size_t at = row.find("<TD"); at != std::string::npos; at = row.find("<TD", at + 1))
            ++n;
        return n;
    };
    const std::vector<rots::persistence_dto::WorldObjDef> items {
        to_world_obj_def(m_proto[0], m_index[0].virt),
        to_world_obj_def(m_proto[1], m_index[1].virt),
    };
    const SelectionResult selection = rots::catalog_exporters::select_tables("keyring");
    ASSERT_TRUE(selection);
    std::ostringstream html;
    ASSERT_TRUE(rots::catalog_exporters::render_objects(items, *selection.value(), html, nullptr));
    const std::string parent_row = row_for_vnum(html.str(), m_index[0].virt);
    const std::string skin_row = row_for_vnum(html.str(), m_index[1].virt);
    EXPECT_NE(parent_row.find("<TD> 500 </TD>"), std::string::npos) << parent_row;
    EXPECT_EQ(cells(skin_row), cells(parent_row)) << parent_row << skin_row;
}

/* A lever with a bad direction, or a bad material, is written with the number in red (not read
 * past dirs[] or the material names). It is in the lever table already, so the problem table at
 * the end, which is for objects no table lists, leaves it out. */
TEST_F(ObjectSkins, Obj2htmlBadLeverDirectionAndMaterialAreShownInRed)
{
    obj_data& lever = m_proto[3];
    lever.obj_flags.type_flag = ITEM_LEVER;
    lever.obj_flags.value[1] = 2;
    rots::persistence_dto::WorldObjDef ok_lever = to_world_obj_def(lever, 4600);
    rots::persistence_dto::WorldObjDef bad_dir = to_world_obj_def(lever, 4601);
    bad_dir.values[1] = 9;
    rots::persistence_dto::WorldObjDef bad_mat = to_world_obj_def(lever, 4602);
    bad_mat.values[1] = 9;
    bad_mat.material = 99;
    const SelectionResult selection = rots::catalog_exporters::select_tables("lever");
    ASSERT_TRUE(selection);
    std::ostringstream html;
    const rots::outcome::Outcome<rots::catalog_exporters::CatalogReport, rots::catalog_exporters::CatalogFailure> report = rots::catalog_exporters::render_objects(
        { ok_lever, bad_dir, bad_mat }, *selection.value(), html, nullptr);
    ASSERT_TRUE(report);
    const std::string rows = html.str();
    EXPECT_NE(rows.find("<TD> south </TD>"), std::string::npos) << rows;
    EXPECT_NE(rows.find("<FONT COLOR=RED> 9 </FONT>"), std::string::npos) << rows;
    EXPECT_NE(rows.find("<FONT COLOR=RED> 99 </FONT>"), std::string::npos) << rows;
    /* every row has the same cells, a bad material included: vnum, name, room, direction,
     * weight, value, level, material, affections */
    size_t cells = 0;
    for (size_t at = rows.find("<TD"); at != std::string::npos; at = rows.find("<TD", at + 1))
        ++cells;
    EXPECT_EQ(cells, 27u) << rows;
    EXPECT_TRUE(report.value()->problems.empty());
    EXPECT_EQ(rows.find("Problem Objects"), std::string::npos);
}

/* obj2html's type words: a type named at a level wins there, a type with a named type below it
 * comes next, and a level with neither takes everything. */
TEST(Obj2html, TypeWordsSelectTablesAndSubtypes)
{
    auto pick = [](std::string_view words) {
        const SelectionResult selection = rots::catalog_exporters::select_tables(words);
        EXPECT_TRUE(selection) << words;
        return selection ? selection.value()->keys : std::vector<std::size_t> { };
    };
    auto contains = [](const std::vector<std::size_t>& keys, std::size_t value) {
        return std::find(keys.begin(), keys.end(), value) != keys.end();
    };

    // Weapon leaves are 4..15 (slashing: 6=2h, 7=1h; piercing: 8=2h, 9=1h); drinkcon is 37.
    const std::vector<std::size_t> weapon = pick("weapon");
    EXPECT_TRUE(contains(weapon, 6));
    EXPECT_TRUE(contains(weapon, 7));
    EXPECT_TRUE(contains(weapon, 8));
    EXPECT_TRUE(contains(weapon, 9));
    EXPECT_FALSE(contains(weapon, 37));

    const std::vector<std::size_t> slash_2h = pick("slash 2h");
    EXPECT_EQ(slash_2h, (std::vector<std::size_t> { 6 }))
        << "two-handed slashing only, not every two-handed weapon";

    const std::vector<std::size_t> two_handed = pick("2h");
    EXPECT_TRUE(contains(two_handed, 6));
    EXPECT_FALSE(contains(two_handed, 7));
    EXPECT_TRUE(contains(two_handed, 8));
    EXPECT_FALSE(contains(two_handed, 9));

    const std::vector<std::size_t> drinkcon = pick("drinkcon");
    EXPECT_EQ(drinkcon, (std::vector<std::size_t> { 37 }));
}

namespace {

// Runs the immortal command from a temporary lib with its own sibling www directory.
class ObjectSkinsCatalog : public ObjectSkins {
protected:
    void SetUp() override
    {
        ObjectSkins::SetUp();
        ASSERT_FALSE(HasFailure());

        // The command gives the page broad permissions. Keep the whole tree private.
        std::error_code error;
        std::filesystem::permissions(".", std::filesystem::perms::owner_all, error);
        ASSERT_FALSE(error) << error.message();
        ASSERT_TRUE(std::filesystem::create_directory("lib", error)) << error.message();
        ASSERT_TRUE(std::filesystem::create_directory("www", error)) << error.message();
        std::filesystem::current_path("lib", error);
        ASSERT_FALSE(error) << error.message();

        // Leave out the intentionally invalid key skin from the base fixture.
        top_of_objt = 3;
        apply_object_skins();
    }

    void TearDown() override
    {
        ObjectSkins::TearDown();
    }

    // Capture just this invocation, even when a previous invocation failed.
    std::string run_catalog(std::string arguments)
    {
        constexpr int OBJECT_CATALOG_COMMAND = 224;
        descriptor_data recipient { };
        TestDescriptorRelease release(&recipient);
        recipient.connected = CON_PLYNG;
        recipient.output = recipient.small_outbuf;
        recipient.bufspace = SMALL_BUFSIZE - 1;
        rots_tests::ScopedGlobal<descriptor_data*> attached(m_ch.desc, &recipient);
        char* input = arguments.data();
        do_obj2html(&m_ch, input, nullptr, OBJECT_CATALOG_COMMAND, 0);
        return recipient.output;
    }

    std::string read_page() const
    {
        std::ifstream page("../www/objects.html", std::ios::binary);
        EXPECT_TRUE(page.is_open());
        return { std::istreambuf_iterator<char>(page), std::istreambuf_iterator<char>() };
    }

    // Compare the entire page including inter-table whitespace and the final newline.
    void expect_page(std::initializer_list<std::string_view> sections) const
    {
        std::string expected(catalog_html::HEADER);
        for (const std::string_view section : sections) {
            expected.append(section);
        }
        expected.append(catalog_html::FOOTER);
        EXPECT_EQ(read_page(), expected);
    }

private:
    rots_tests::TemporaryWorkingDirectory scratch; // Restores the working directory on every exit.
};

constexpr std::string_view USAGE = "Usage: obj2html [ <types> ] [ <subtypes> ] | all\r\n";
constexpr std::string_view WEAPON_REPLY = "Found 1 matching types and subtypes.\r\n"
                                          "Constructing object table 'One-handed Whips and Flails':\n"
                                          "  4512  4513  4514\r\n"
                                          "\r\nTable 'One-handed Whips and Flails' created with 3 entries.\r\n"
                                          "Total output: 1 tables and 3 entries.\r\n";

TEST_F(ObjectSkinsCatalog, AppliesTheLegacyPagePermissionsOnCreationAndRewrite)
{
    namespace filesystem = std::filesystem;
    const filesystem::path page = "../www/objects.html";
    std::error_code error;
    for (const char* phase : { "create", "rewrite" }) {
        SCOPED_TRACE(phase);
        ASSERT_EQ(run_catalog("weapon"), WEAPON_REPLY);
        const std::filesystem::file_status status = filesystem::symlink_status(page, error);
        ASSERT_FALSE(error) << error.message();
        ASSERT_TRUE(filesystem::is_regular_file(status));
        EXPECT_EQ(status.permissions(), filesystem::perms::all);

        // Force the next export to restore the mode even if the file already exists.
        filesystem::permissions(page, filesystem::perms::owner_read | filesystem::perms::owner_write, error);
        ASSERT_FALSE(error) << error.message();
    }
}

TEST_F(ObjectSkinsCatalog, RejectsMissingPartialAndUnknownKeywordsWithoutReplacingThePage)
{
    EXPECT_EQ(run_catalog("WeApOn"), WEAPON_REPLY);
    expect_page({ catalog_html::WEAPONS });
    for (const char* selection : { "", "weap", "nonsense" }) {
        SCOPED_TRACE(selection);
        EXPECT_EQ(run_catalog(selection), USAGE);
        expect_page({ catalog_html::WEAPONS });
    }
}

TEST_F(ObjectSkinsCatalog, StopsCountingAtAllAndReplacesTheWholePageBetweenSelections)
{
    constexpr std::string_view ALL_TABLES = "Constructing object table 'One-handed Whips and Flails':\n"
                                            "  4512  4513  4514\r\n"
                                            "\r\nTable 'One-handed Whips and Flails' created with 3 entries.\r\n"
                                            "Constructing object table 'Keys':\n"
                                            "  4600\r\n"
                                            "\r\nTable 'Keys' created with 1 entries.\r\n"
                                            "Total output: 2 tables and 4 entries.\r\n";

    std::string first_reply = "Found 1 matching types and subtypes.\r\n";
    first_reply.append(ALL_TABLES);
    EXPECT_EQ(run_catalog("weapon all"), first_reply);
    expect_page({ catalog_html::WEAPONS, catalog_html::KEYS });

    EXPECT_EQ(run_catalog("key unknown KEY"), "Found 2 matching types and subtypes.\r\n"
                                              "Constructing object table 'Keys':\n"
                                              "  4600\r\n"
                                              "\r\nTable 'Keys' created with 1 entries.\r\n"
                                              "Total output: 1 tables and 1 entries.\r\n");
    expect_page({ catalog_html::KEYS });

    std::string last_reply = "Found 0 matching types and subtypes.\r\n";
    last_reply.append(ALL_TABLES);
    EXPECT_EQ(run_catalog("all weapon"), last_reply);
    expect_page({ catalog_html::WEAPONS, catalog_html::KEYS });
}

TEST_F(ObjectSkinsCatalog, RecoversAfterFailedOpenWithoutKeepingAnyEarlierRows)
{
    std::error_code error;
    ASSERT_TRUE(std::filesystem::remove("../www", error)) << error.message();
    EXPECT_EQ(run_catalog("weapon key"), "Found 2 matching types and subtypes.\r\n"
                                         "Failed to start the HTML dump.\r\n");

    ASSERT_TRUE(std::filesystem::create_directory("../www", error)) << error.message();
    EXPECT_EQ(run_catalog("whip"), WEAPON_REPLY);
    expect_page({ catalog_html::WEAPONS });

    EXPECT_EQ(run_catalog("weapon slash"), "Found 2 matching types and subtypes.\r\n"
                                           "Total output: 0 tables and 0 entries.\r\n");
    expect_page({ });

    top_of_objt = -1;
    EXPECT_EQ(run_catalog("all"), "Found 0 matching types and subtypes.\r\n"
                                  "Total output: 0 tables and 0 entries.\r\n");
    expect_page({ });
}

TEST_F(ObjectSkinsCatalog, CountsOnlyProblemParentsAndOmitsGizmosAndAppendixProgress)
{
    m_proto[0].obj_flags.value[2] = 12;
    const std::shared_ptr<const object_text> original_text = m_proto[2].shared_text();
    object_text::fields placeholder;
    placeholder.short_description = "gizmo";
    std::shared_ptr<const object_text> text = create_object_text(std::move(placeholder));
    m_proto[2].set_text(std::move(text));
    apply_object_skins();

    EXPECT_EQ(run_catalog("all"), "Found 0 matching types and subtypes.\r\n"
                                  "Constructing object table 'Keys':\n"
                                  "  4600\r\n"
                                  "\r\nTable 'Keys' created with 1 entries.\r\n"
                                  "1 problem object listed at the end.\r\n"
                                  "Total output: 1 tables and 1 entries.\r\n");
    expect_page({ catalog_html::KEYS, catalog_html::PROBLEMS });

    m_proto[0].obj_flags.value[2] = 0;
    m_proto[2].set_text(original_text);
    apply_object_skins();
    EXPECT_EQ(run_catalog("weapon"), WEAPON_REPLY);
    expect_page({ catalog_html::WEAPONS });
}

TEST_F(ObjectSkinsCatalog, KeepsDuplicateNumbersAndGroupsTheSkinWithTheResolvedParentBeforeWrapping)
{
    // The two definitions of 5004 differ in level, name and capacity. The second
    // resolves as the parent, so its skin must precede the lower-level namesake.
    constexpr int PROTOTYPES = 12;
    constexpr int DUPLICATE_NUMBER = 5004;
    constexpr int PARENT = 5;
    constexpr int SKIN = 6;
    std::array<index_data, PROTOTYPES> indices { };
    std::array<obj_data, PROTOTYPES> prototypes { };
    for (int position = 0; position < PROTOTYPES; ++position) {
        indices[position].virt = 5000 + position;
        obj_data& prototype = prototypes[position];
        clear_object(&prototype);
        prototype.item_number = position;
        prototype.obj_flags.type_flag = ITEM_KEYRING;
        prototype.obj_flags.value[0] = 100 + position;
        object_text::fields fields;
        fields.short_description = "ring " + std::to_string(position);
        std::shared_ptr<const object_text> text = create_object_text(std::move(fields));
        prototype.set_text(std::move(text));
    }
    indices[PARENT].virt = DUPLICATE_NUMBER;
    prototypes[PARENT].obj_flags.level = 20;
    prototypes[SKIN].obj_flags.skin_base = DUPLICATE_NUMBER;

    rots_tests::ScopedGlobal<index_data*> index_table(obj_index, indices.data());
    rots_tests::ScopedGlobal<obj_data*> object_table(obj_proto, prototypes.data());
    rots_tests::ScopedGlobal<int> last_index(top_of_objt, PROTOTYPES - 1);
    ASSERT_EQ(real_object(DUPLICATE_NUMBER), PARENT);
    apply_object_skins();
    ASSERT_EQ(prototypes[SKIN].obj_flags.value[0], 105);
    // An unresolved skin in the live table is omitted, even when it has its own stats.
    prototypes.back().obj_flags.skin_base = 9999;

    EXPECT_EQ(run_catalog("keyring"), "Found 1 matching types and subtypes.\r\n"
                                      "Constructing object table 'Keyrings':\n"
                                      "  5004  5006  5000  5001  5002  5003  5004  5007  5008  5009\r\n"
                                      "  5010\r\n"
                                      "\r\nTable 'Keyrings' created with 11 entries.\r\n"
                                      "Total output: 1 tables and 11 entries.\r\n");
    const std::string page = read_page();
    const std::size_t parent = page.find("<TD ALIGN=LEFT> ring 5 </TD>\n         <TD> 105 </TD>");
    const std::size_t skin = page.find("&nbsp;&nbsp;- ring 6 <I>(#5004)</I>");
    const std::size_t first_tied = page.find("<TD ALIGN=LEFT> ring 0 </TD>");
    const std::size_t namesake = page.find("<TD ALIGN=LEFT> ring 4 </TD>\n         <TD> 104 </TD>");
    ASSERT_NE(namesake, std::string::npos);
    EXPECT_LT(parent, skin);
    EXPECT_LT(skin, first_tied);
    EXPECT_LT(first_tied, namesake);
    EXPECT_EQ(page.find("ring 11"), std::string::npos);
}

TEST_F(ObjectSkinsCatalog, ListsOutOfRangeAffectInProblemTableWithoutAborting)
{
    ASSERT_EQ(run_catalog("weapon"), WEAPON_REPLY);
    m_proto[0].affected[0].location = 41;
    m_proto[0].affected[0].modifier = 5;
    EXPECT_EQ(run_catalog("weapon"),
        "Found 1 matching types and subtypes.\r\n"
        "1 problem object listed at the end.\r\n"
        "Total output: 0 tables and 0 entries.\r\n");
    const std::string page = read_page();
    EXPECT_NE(page.find("Problem Objects"), std::string::npos);
    EXPECT_NE(page.find("affect location 41 is not supported"), std::string::npos);
}

TEST(Obj2html, DisplayTablesAndWeaponMathMatchLegacyDefinitions)
{
    const SelectionResult all = rots::catalog_exporters::select_tables("all");
    ASSERT_TRUE(all);

    // Every weapon type 0..15 matches legacy verb and get_weapon_damage().
    for (int wtype = 0; wtype <= 15; ++wtype) {
        obj_data obj { };
        clear_object(&obj);
        obj.obj_flags.type_flag = ITEM_WEAPON;
        obj.obj_flags.value[0] = 7;
        obj.obj_flags.value[1] = 2;
        obj.obj_flags.value[2] = 2;
        obj.obj_flags.value[3] = wtype;
        obj.obj_flags.level = 12;
        obj.obj_flags.weight = 15;
        char short_buf[] = "test blade";
        obj.short_description = short_buf;

        const rots::persistence_dto::WorldObjDef def = to_world_obj_def(obj, 7000 + wtype);
        std::ostringstream html;
        ASSERT_TRUE(rots::catalog_exporters::render_objects({ def }, *all.value(), html, nullptr));

        if (wtype <= 14) {
            const std::string want_verb = std::string("<TD> ")
                + attack_hit_text[weapon_hit_type(wtype) - TYPE_HIT].singular + " </TD>";
            EXPECT_NE(html.str().find(want_verb), std::string::npos) << "wtype=" << wtype;
            char want_dam[64];
            std::snprintf(want_dam, sizeof(want_dam), "<TD> %.1f </TD>",
                get_weapon_damage(&obj) / 10.0);
            EXPECT_NE(html.str().find(want_dam), std::string::npos) << "wtype=" << wtype;
        } else {
            EXPECT_NE(html.str().find("weapon type 15 is not a weapon type"), std::string::npos);
        }
    }

    // Sweep OB, parry, bulk and weight corners. At weight 108 and bulk 10, one point of energy
    // regeneration changes the damage.
    for (const int ob : { -10, -8, -1, 0, 7, 41 }) {
        for (const int parry : { -10, -8, -1, 0, 6 }) {
            for (const int bulk : { 0, 2, 6, 10 }) {
                for (const int weight : { 0, 5, 50, 108 }) {
                    obj_data obj { };
                    clear_object(&obj);
                    obj.obj_flags.type_flag = ITEM_WEAPON;
                    obj.obj_flags.value[0] = ob;
                    obj.obj_flags.value[1] = parry;
                    obj.obj_flags.value[2] = bulk;
                    obj.obj_flags.value[3] = 3;
                    obj.obj_flags.level = 15;
                    obj.obj_flags.weight = weight;
                    char short_buf[] = "sweep";
                    obj.short_description = short_buf;

                    const rots::persistence_dto::WorldObjDef def = to_world_obj_def(obj, 7100);
                    std::ostringstream html;
                    ASSERT_TRUE(rots::catalog_exporters::render_objects(
                        { def }, *all.value(), html, nullptr));
                    char want_dam[64];
                    std::snprintf(want_dam, sizeof(want_dam), "<TD> %.1f </TD>",
                        get_weapon_damage(&obj) / 10.0);
                    EXPECT_NE(html.str().find(want_dam), std::string::npos)
                        << "ob=" << ob << " parry=" << parry << " bulk=" << bulk
                        << " weight=" << weight << " want=" << want_dam;
                }
            }
        }
    }

    // Armor absorb parity across wear slots.
    for (const int wear : { ITEM_WEAR_HEAD, ITEM_WEAR_BODY, ITEM_WEAR_ARMS, ITEM_WEAR_LEGS }) {
        for (const int enc : { 0, 2, 6 }) {
            obj_data obj { };
            clear_object(&obj);
            obj.obj_flags.type_flag = ITEM_ARMOR;
            obj.obj_flags.wear_flags = wear;
            obj.obj_flags.value[1] = 1;
            obj.obj_flags.value[2] = enc;
            obj.obj_flags.level = 20;
            obj.obj_flags.weight = 120;
            char short_buf[] = "plate";
            obj.short_description = short_buf;
            const rots::persistence_dto::WorldObjDef def = to_world_obj_def(obj, 7200);
            std::ostringstream html;
            ASSERT_TRUE(rots::catalog_exporters::render_objects(
                { def }, *all.value(), html, nullptr));
            const std::string want = "<TD> " + std::to_string(armor_absorb(&obj)) + " </TD>";
            EXPECT_NE(html.str().find(want), std::string::npos) << want;
        }
    }

    // Entry-by-entry parity for apply_types[], object_materials[], and dirs[].
    for (int loc = 0; std::strcmp(apply_types[loc], "\n") != 0; ++loc) {
        rots::persistence_dto::WorldObjDef def;
        def.number = rots::domain_ids::ObjVnum { 7300 + loc };
        def.type = ITEM_KEY;
        def.short_description = "aff";
        def.affects[0] = { loc, 1 };
        std::ostringstream html;
        ASSERT_TRUE(rots::catalog_exporters::render_objects({ def }, *all.value(), html, nullptr))
            << "loc=" << loc;
        const std::string want = std::string(" +1 ") + apply_types[loc] + " </TD>";
        EXPECT_NE(html.str().find(want), std::string::npos) << want;
    }
    for (int mat = 0; mat < num_of_object_materials; ++mat) {
        rots::persistence_dto::WorldObjDef def;
        def.number = rots::domain_ids::ObjVnum { 7400 + mat };
        def.type = ITEM_KEY;
        def.short_description = "mat";
        def.material = mat;
        std::ostringstream html;
        ASSERT_TRUE(rots::catalog_exporters::render_objects({ def }, *all.value(), html, nullptr));
        const std::string want = std::string("<TD> ") + object_materials[mat] + " </TD>";
        EXPECT_NE(html.str().find(want), std::string::npos) << want;
    }
    for (int dir = 0; std::strcmp(dirs[dir], "\n") != 0; ++dir) {
        rots::persistence_dto::WorldObjDef def;
        def.number = rots::domain_ids::ObjVnum { 7500 + dir };
        def.type = ITEM_LEVER;
        def.short_description = "lev";
        def.values[1] = dir;
        std::ostringstream html;
        ASSERT_TRUE(rots::catalog_exporters::render_objects({ def }, *all.value(), html, nullptr));
        const std::string want = std::string("<TD> ") + dirs[dir] + " </TD>";
        EXPECT_NE(html.str().find(want), std::string::npos) << want;
    }
}

} // namespace
