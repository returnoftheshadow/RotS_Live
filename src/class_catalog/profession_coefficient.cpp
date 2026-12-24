#include "rots/class_catalog/profession_coefficient.h"

#include "rots/class_catalog/race_traits.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace rots::class_catalog {

namespace {

    // What an Uruk-Hai loses from the mage coefficient.
    constexpr int URUK_MAGE_PENALTY = 100;

    // 100 times the square root of the index, rounded down.
    constexpr std::array<int, MAX_COEFFICIENT_POINTS + 1> SQUARE_ROOT_COEFFICIENTS = {
        0,
        100,
        141,
        173,
        200,
        223,
        244,
        264,
        282,
        300,
        316,
        331,
        346,
        360,
        374,
        387,
        400,
        412,
        424,
        435,
        447,
        458,
        469,
        479,
        489,
        500,
        509,
        519,
        529,
        538,
        547,
        556,
        565,
        574,
        583,
        591,
        600,
        608,
        616,
        624,
        632,
        640,
        648,
        655,
        663,
        670,
        678,
        685,
        692,
        700,
        707,
        714,
        721,
        728,
        734,
        741,
        748,
        754,
        761,
        768,
        774,
        781,
        787,
        793,
        800,
        806,
        812,
        818,
        824,
        830,
        836,
        842,
        848,
        854,
        860,
        866,
        871,
        877,
        883,
        888,
        894,
        900,
        905,
        911,
        916,
        921,
        927,
        932,
        938,
        943,
        948,
        953,
        959,
        964,
        969,
        974,
        979,
        984,
        989,
        994,
        1000,
        1004,
        1009,
        1014,
        1019,
        1024,
        1029,
        1034,
        1039,
        1044,
        1048,
        1053,
        1058,
        1063,
        1067,
        1072,
        1077,
        1081,
        1086,
        1090,
        1095,
        1100,
        1104,
        1109,
        1113,
        1118,
        1122,
        1126,
        1131,
        1135,
        1140,
        1144,
        1148,
        1153,
        1157,
        1161,
        1166,
        1170,
        1174,
        1178,
        1183,
        1187,
        1191,
        1195,
        1200,
        1204,
        1208,
        1212,
        1216,
        1220,
        1224,
        1228,
        1232,
        1236,
        1240,
        1244,
        1248,
        1252,
        1256,
        1260,
        1264,
        1268,
        1272,
        1276,
        1280,
        1284,
        1288,
        1292,
        1296,
        1300,
        1303,
    };

} // namespace

int square_root_coefficient(int points)
{
    const int clamped_points = std::clamp(points, 0, MAX_COEFFICIENT_POINTS);
    return SQUARE_ROOT_COEFFICIENTS[static_cast<std::size_t>(clamped_points)];
}

int doubled_square_root_coefficient(int value)
{
    const double root = std::sqrt(value);
    return static_cast<int>(root * 200.0);
}

// Applies racial scaling to the base square-root coefficient: two thirds rounded up for Orcs,
// and minus URUK_MAGE_PENALTY for Uruk-Hai mages.
int profession_coefficient(int points, int profession, int race)
{
    const int coefficient = square_root_coefficient(points);
    if (race == RACE_ORC) {
        return (coefficient * 2 + 2) / 3;
    }

    if (race == RACE_URUK_HAI && profession == PROFESSION_MAGE) {
        return coefficient - URUK_MAGE_PENALTY;
    }
    return coefficient;
}

// Weights warrior x3, ranger x2, mystic x1, mage x0 (scaled by 4/7 for Orcs), then returns
// 200 times the square root rounded down.
int hit_point_coefficient(const ProfessionPoints::Split& points, int race)
{
    double weighted_points = 3.0 * points[PROFESSION_WARRIOR] + 2.0 * points[PROFESSION_RANGER]
        + points[PROFESSION_MYSTIC];
    if (race == RACE_ORC) {
        weighted_points = weighted_points * 4.0 / 7.0;
    }
    const double root = std::sqrt(weighted_points);
    return static_cast<int>(root * 200.0);
}

} // namespace rots::class_catalog
