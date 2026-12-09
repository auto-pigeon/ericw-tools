#include "test_qbsp.hh"

#include <qbsp/brush.hh>
#include <qbsp/brushbsp.hh>
#include <qbsp/qbsp.hh>
#include <qbsp/map.hh>
#include <qbsp/csg.hh>
#include <common/fs.hh>
#include <common/bsputils.hh>
#include <common/decompile.hh>
#include <common/mapfile.hh>
#include <common/prtfile.hh>
#include <common/qvec.hh>
#include <common/log.hh>
#include <testmaps.hh>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <functional>
#include <iterator>
#include <cstring>
#include <stdexcept>
#include <tuple>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include "test_main.hh"

// FIXME: Clear global data (planes, etc) between each test

const mapface_t *Mapbrush_FirstFaceWithTextureName(const mapbrush_t &brush, const std::string &texname)
{
    for (auto &face : brush.faces) {
        if (face.texname == texname) {
            return &face;
        }
    }
    return nullptr;
}

void CheckFaceNormal(const mbsp_t *bsp, const mface_t *face)
{
    qvec3d face_normal_from_plane = Face_Normal(bsp, face);

    auto winding = Face_Winding(bsp, face);
    winding.remove_colinear();
    if (winding.size() < 3)
        return;

    auto winding_plane = winding.plane();

    EXPECT_GT(qv::dot(face_normal_from_plane, winding_plane.normal), 0.0);
}

void CheckBsp(const mbsp_t *bsp)
{
    for (const mface_t &face : bsp->dfaces) {
        CheckFaceNormal(bsp, &face);
    }
}

mapentity_t &LoadMap(const char *map, size_t length)
{
    ::map.reset();
    qbsp_options.reset();

    qbsp_options.target_version = &bspver_q1;
    qbsp_options.target_game = qbsp_options.target_version->game;

    parser_source_location base_location{testing::UnitTest::GetInstance()->current_test_info()->name()};
    mapfile::map_file_t m = mapfile::parse(std::string_view(map, length), base_location);

    // FIXME: adds the brush to the global map...
    texture_def_issues_t issue_stats;
    mapentity_t &entity = ::map.entities.emplace_back();
    ParseEntity(m.entities.at(0), entity, issue_stats);

    CalculateWorldExtent();

    return entity;
}

mapentity_t &LoadMap(const char *map)
{
    return LoadMap(map, strlen(map));
}

mapentity_t &LoadMapPath(const std::filesystem::path &name)
{
    auto filename = std::filesystem::path(testmaps_dir) / name;
    fs::data file_data = fs::load(filename);
    return LoadMap(reinterpret_cast<const char *>(file_data->data()), file_data->size());
}

#include <common/bspinfo.hh>

std::tuple<mbsp_t, bspxentries_t, std::optional<prtfile_t>> LoadTestmap(
    const std::filesystem::path &name, std::vector<std::string> extra_args)
{
    auto map_path = std::filesystem::path(testmaps_dir) / name;
    auto bsp_path = map_path;
    bsp_path.replace_extension(".bsp");

    return LoadTestmap(map_path, bsp_path, extra_args);
}

std::tuple<mbsp_t, bspxentries_t, std::optional<prtfile_t>> LoadTestmap(
    const std::filesystem::path &map_path, const std::filesystem::path &bsp_path, std::vector<std::string> extra_args)
{
    auto wal_metadata_path = std::filesystem::path(testmaps_dir) / "q2_wal_metadata";

    std::vector<std::string> args{""}; // the exe path, which we're ignoring in this case
    if (std::ranges::find(extra_args, "-path") == extra_args.end()) {
        extra_args.push_back("-path");
        extra_args.push_back(wal_metadata_path.string());
    }

    if (!tests_verbose) {
        args.push_back("-noverbose");
    } else {
        args.push_back("-nopercent");
        args.push_back("-loghulls");
        args.push_back("-verbose");
    }

    for (auto &arg : extra_args) {
        args.push_back(arg);
    }
    args.push_back(map_path.string());
    args.push_back(bsp_path.string());

    // run qbsp

    InitQBSP(args);
    ProcessFile();

    const char *destdir = "";

    // read cmake variables TEST_QUAKE_MAP_EXPORT_DIR / TEST_QUAKE2_MAP_EXPORT_DIR
    if (qbsp_options.target_game->id == GAME_QUAKE_II) {
        destdir = test_quake2_maps_dir;
    } else if (qbsp_options.target_game->id == GAME_QUAKE) {
        destdir = test_quake_maps_dir;
    } else if (qbsp_options.target_game->id == GAME_HEXEN_II) {
        destdir = test_hexen2_maps_dir;
    } else if (qbsp_options.target_game->id == GAME_HALF_LIFE) {
        destdir = test_halflife_maps_dir;
    }

    // copy .bsp to game's basedir/maps directory, for easy in-game testing
    if (strlen(destdir) > 0) {
        auto dest = fs::path(destdir) / map_path.filename();
        dest.replace_extension(".bsp");
        fs::copy(qbsp_options.bsp_path, dest, fs::copy_options::overwrite_existing);
        logging::print("copied from {} to {}\n", qbsp_options.bsp_path, dest);
    }

    // re-open the .bsp and return it
    qbsp_options.bsp_path.replace_extension("bsp");

    bspdata_t bspdata;
    LoadBSPFile(qbsp_options.bsp_path, &bspdata);

    bspdata.version->game->init_filesystem(qbsp_options.bsp_path, qbsp_options);

    ConvertBSPFormat(&bspdata, &bspver_generic);

    CheckBsp(&std::get<mbsp_t>(bspdata.bsp));

    // write to .json for inspection
    serialize_bsp(std::get<mbsp_t>(bspdata.bsp), bspdata.bspx.entries,
        fs::path(qbsp_options.bsp_path).replace_extension(".bsp.json"));

    std::optional<prtfile_t> prtfile;
    if (const auto prtpath = fs::path(bsp_path).replace_extension(".prt"); fs::exists(prtpath)) {
        prtfile = {LoadPrtFile(prtpath, bspdata.loadversion)};
    }

    // decompile .bsp hulls
    if (qbsp_options.target_game->id == GAME_QUAKE) {
        fs::path decompiled_map_path = qbsp_options.bsp_path;
        decompiled_map_path.replace_extension("");
        decompiled_map_path.replace_filename(decompiled_map_path.stem().string() + "-decompiled-hull1");
        decompiled_map_path.replace_extension(".map");

        std::ofstream f(decompiled_map_path);

        if (!f)
            Error("couldn't open {} for writing\n", decompiled_map_path);

        decomp_options options;
        options.hullnum = 1;

        DecompileBSP(&std::get<mbsp_t>(bspdata.bsp), options, f);
    }

    return std::make_tuple(
        std::move(std::get<mbsp_t>(bspdata.bsp)), std::move(bspdata.bspx.entries), std::move(prtfile));
}

std::tuple<mbsp_t, bspxentries_t, std::optional<prtfile_t>> LoadTestmapQ2(
    const std::filesystem::path &name, std::vector<std::string> extra_args)
{
#if 0
    return LoadTestmapRef(name);
#else
    extra_args.insert(extra_args.begin(), "-q2bsp");
    return LoadTestmap(name, extra_args);
#endif
}

std::tuple<mbsp_t, bspxentries_t, std::optional<prtfile_t>> LoadTestmapQ1(
    const std::filesystem::path &name, std::vector<std::string> extra_args)
{
#if 0
    return LoadTestmapRefQ1(name);
#else
    return LoadTestmap(name, extra_args);
#endif
}

void CheckFilled(const mbsp_t &bsp, hull_index_t hullnum)
{
    int32_t contents = BSP_FindContentsAtPoint(&bsp, hullnum, &bsp.dmodels[0], qvec3d{8192, 8192, 8192});

    if (bsp.loadversion->game->id == GAME_QUAKE_II) {
        EXPECT_EQ(contents, Q2_CONTENTS_SOLID);
    } else {
        EXPECT_EQ(contents, CONTENTS_SOLID);
    }
}

void CheckFilled(const mbsp_t &bsp)
{
    if (bsp.loadversion->game->id == GAME_QUAKE_II) {
        CheckFilled(bsp, 0);
    } else {
        auto hullsizes = bsp.loadversion->game->get_hull_sizes();
        for (int i = 0; i < hullsizes.size(); ++i) {
            CheckFilled(bsp, i);
        }
    }
}

#if 0
mbsp_t LoadBsp(const std::filesystem::path &path_in)
{
    std::filesystem::path path = path_in;

    bspdata_t bspdata;
    LoadBSPFile(path, &bspdata);

    ConvertBSPFormat(&bspdata, &bspver_generic);

    return std::get<mbsp_t>(bspdata.bsp);
}
#endif

std::map<std::string, std::vector<const mface_t *>> MakeTextureToFaceMap(const mbsp_t &bsp)
{
    std::map<std::string, std::vector<const mface_t *>> result;

    for (auto &face : bsp.dfaces) {
        result[Face_TextureName(&bsp, &face)].push_back(&face);
    }

    return result;
}

const texvecf &GetTexvecs(const char *map, const char *texname)
{
    mapentity_t &worldspawn = LoadMap(map);

    const mapbrush_t &mapbrush = worldspawn.mapbrushes.front();
    const mapface_t *mapface = Mapbrush_FirstFaceWithTextureName(mapbrush, "tech02_1");
    Q_assert(nullptr != mapface);

    return mapface->get_texvecs();
}

std::vector<std::string> TexNames(const mbsp_t &bsp, std::vector<const mface_t *> faces)
{
    std::vector<std::string> result;
    for (auto &face : faces) {
        result.push_back(Face_TextureName(&bsp, face));
    }
    return result;
}

std::vector<const mface_t *> FacesWithTextureName(const mbsp_t &bsp, const std::string &name)
{
    std::vector<const mface_t *> result;
    for (auto &face : bsp.dfaces) {
        if (Face_TextureName(&bsp, &face) == name) {
            result.push_back(&face);
        }
    }
    return result;
}

// https://github.com/ericwa/ericw-tools/issues/158
TEST(qbsp, testTextureIssue)
{
    const char *bufActual = R"(
    {
        "classname" "worldspawn"
        "wad" "Q.wad"
        {
            ( -104 -4 23.999998 ) ( -96.000252 -4 39.999489 ) ( -96.000252 4 39.999489 ) skip 0 0 0 1.000000 1.000000 0 0 0
            ( -135.996902 4 80.001549 ) ( -152 4 72 ) ( -104 4 23.999998 ) skip 0 -11 -45 1.000000 -1.070000 0 0 0
            ( -152 -4 72 ) ( -135.996902 -4 80.001549 ) ( -95.998451 -4 40.003094 ) skip 0 -11 -45 1.000000 -1.070000 0 0 0
            ( -96.000633 -4 40.000637 ) ( -136 -4 80.000008 ) ( -136 4 80.000008 ) skip 0 0 0 1.000000 1.000000 0 0 0
            ( -136 -4 80 ) ( -152 -4 72 ) ( -152 4 72 ) skip 0 0 0 1.000000 1.000000 0 0 0
            ( -152 -4 72.000008 ) ( -104.000168 -4 24.000172 ) ( -104.000168 4 24.000172 ) tech02_1 0 -8 0 1.000000 0.750000 0 0 0
        }
    }
    )";

    const char *bufExpected = R"(
    {
        "classname" "worldspawn"
        "wad" "Q.wad"
        {
            ( -104 -4 23.999998 ) ( -96.000252 -4 39.999489 ) ( -96.000252 4 39.999489 ) skip 0 0 0 1.000000 1.000000 0 0 0
            ( -135.996902 4 80.001549 ) ( -152 4 72 ) ( -104 4 23.999998 ) skip 0 -11 -45 1.000000 -1.070000 0 0 0
            ( -152 -4 72 ) ( -135.996902 -4 80.001549 ) ( -95.998451 -4 40.003094 ) skip 0 -11 -45 1.000000 -1.070000 0 0 0
            ( -96.000633 -4 40.000637 ) ( -136 -4 80.000008 ) ( -136 4 80.000008 ) skip 0 0 0 1.000000 1.000000 0 0 0
            ( -136 -4 80 ) ( -152 -4 72 ) ( -152 4 72 ) skip 0 0 0 1.000000 1.000000 0 0 0
            ( -152 -4 72 ) ( -104 -4 24 ) ( -104 4 24 ) tech02_1 0 -8 0 1 0.75 0 0 0
        }
    }
    )";

    const auto texvecsExpected = GetTexvecs(bufExpected, "tech02_1");
    const auto texvecsActual = GetTexvecs(bufActual, "tech02_1");

    // not going to fix #158 for now
#if 0
    for (int i=0; i<2; i++) {
        for (int j=0; j<4; j++) {
            EXPECT_EQ(doctest::Approx(texvecsExpected[i][j]), texvecsActual[i][j]);
        }
    }
#endif
}

TEST(qbsp, duplicatePlanes)
{
    // a brush from e1m4.map with 7 planes, only 6 unique.
    const char *mapWithDuplicatePlanes = R"(
    {
        "classname"	"worldspawn"
        {
            ( 512 120 1184 ) ( 512 104 1184 ) ( 512 8 1088 ) WBRICK1_5 0 0 0 1.000000 1.000000
            ( 1072 104 1184 ) ( 176 104 1184 ) ( 176 8 1088 ) WBRICK1_5 0 0 0 1.000000 1.000000
            ( 896 56 1184 ) ( 896 72 1184 ) ( 896 -24 1088 ) WBRICK1_5 0 0 0 1.000000 1.000000
            ( 176 88 1184 ) ( 1072 88 1184 ) ( 1072 -8 1088 ) WBRICK1_5 0 0 0 1.000000 1.000000
            ( 176 88 1184 ) ( 176 104 1184 ) ( 1072 104 1184 ) WBRICK1_5 0 0 0 1.000000 1.000000
            ( 1072 8 1088 ) ( 176 8 1088 ) ( 176 -8 1088 ) WBRICK1_5 0 0 0 1.000000 1.000000
            ( 960 8 1088 ) ( 864 104 1184 ) ( 848 104 1184 ) WBRICK1_5 0 0 0 1.000000 1.000000
        }
    }
    )";

    mapentity_t &worldspawn = LoadMap(mapWithDuplicatePlanes);
    ASSERT_EQ(1, worldspawn.mapbrushes.size());
    EXPECT_EQ(6, worldspawn.mapbrushes.front().faces.size());

    auto *game = bspver_q1.game;

    auto brush = LoadBrush(
        worldspawn, worldspawn.mapbrushes.front(), game->create_contents_from_native(CONTENTS_SOLID), 0, std::nullopt);
    EXPECT_EQ(6, brush->sides.size());
}

TEST(qbsp, emptyBrush)
{
    SCOPED_TRACE("the empty brush should be discarded");
    const char *map_with_empty_brush = R"(
// entity 0
{
"mapversion" "220"
"classname" "worldspawn"
// brush 0
{
( 80 -64 -16 ) ( 80 -63 -16 ) ( 80 -64 -15 ) __TB_empty [ 0 -1 0 0 ] [ 0 0 -1 0 ] 0 1 1
( 80 -64 -16 ) ( 80 -64 -15 ) ( 81 -64 -16 ) __TB_empty [ 1 0 0 0 ] [ 0 0 -1 0 ] 0 1 1
( 80 -64 -16 ) ( 81 -64 -16 ) ( 80 -63 -16 ) __TB_empty [ -1 0 0 0 ] [ 0 -1 0 0 ] 0 1 1
( 208 64 16 ) ( 208 65 16 ) ( 209 64 16 ) __TB_empty [ 1 0 0 0 ] [ 0 -1 0 0 ] 0 1 1
( 208 64 16 ) ( 209 64 16 ) ( 208 64 17 ) __TB_empty [ -1 0 0 0 ] [ 0 0 -1 0 ] 0 1 1
( 208 64 16 ) ( 208 64 17 ) ( 208 65 16 ) __TB_empty [ 0 1 0 0 ] [ 0 0 -1 0 ] 0 1 1
}
{
}
// brush 1
{
( -64 -64 -16 ) ( -64 -63 -16 ) ( -64 -64 -15 ) __TB_empty [ 0 -1 0 0 ] [ 0 0 -1 0 ] 0 1 1
( -64 -64 -16 ) ( -64 -64 -15 ) ( -63 -64 -16 ) __TB_empty [ 1 0 0 0 ] [ 0 0 -1 0 ] 0 1 1
( -64 -64 -16 ) ( -63 -64 -16 ) ( -64 -63 -16 ) __TB_empty [ -1 0 0 0 ] [ 0 -1 0 0 ] 0 1 1
( 64 64 16 ) ( 64 65 16 ) ( 65 64 16 ) __TB_empty [ 1 0 0 0 ] [ 0 -1 0 0 ] 0 1 1
( 64 64 16 ) ( 65 64 16 ) ( 64 64 17 ) __TB_empty [ -1 0 0 0 ] [ 0 0 -1 0 ] 0 1 1
( 64 64 16 ) ( 64 64 17 ) ( 64 65 16 ) __TB_empty [ 0 1 0 0 ] [ 0 0 -1 0 ] 0 1 1
}
}
    )";

    mapentity_t &worldspawn = LoadMap(map_with_empty_brush);
    ASSERT_EQ(2, worldspawn.mapbrushes.size());
    ASSERT_EQ(6, worldspawn.mapbrushes[0].faces.size());
    ASSERT_EQ(6, worldspawn.mapbrushes[1].faces.size());
}

/**
 * Test that this skip face gets auto-corrected.
 */
TEST(qbsp, InvalidTextureProjection)
{
    const char *map = R"(
    // entity 0
    {
        "classname" "worldspawn"
        // brush 0
        {
            ( -64 -64 -16 ) ( -64 -63 -16 ) ( -64 -64 -15 ) +2butn [ 0 -1 0 0 ] [ 0 0 -1 0 ] 0 1 1
            ( 64 64 16 ) ( 64 64 17 ) ( 64 65 16 ) +2butn [ 0 1 0 0 ] [ 0 0 -1 0 ] 0 1 1
            ( -64 -64 -16 ) ( -64 -64 -15 ) ( -63 -64 -16 ) +2butn [ 1 0 0 0 ] [ 0 0 -1 0 ] 0 1 1
            ( 64 64 16 ) ( 65 64 16 ) ( 64 64 17 ) +2butn [ -1 0 0 0 ] [ 0 0 -1 0 ] 0 1 1
            ( 64 64 64 ) ( 64 65 64 ) ( 65 64 64 ) +2butn [ 1 0 0 -0 ] [ 0 -1 0 -0 ] -0 1 1
            ( -64 -64 -0 ) ( -63 -64 -0 ) ( -64 -63 -0 ) skip [ 0 0 0 0 ] [ 0 0 0 0 ] -0 1 1
        }
    }
    )";

    mapfile::map_file_t m;
    parser_t p(map, parser_source_location());
    m.parse(p);

    ASSERT_EQ(1, m.entities[0].brushes.size());

    const auto *face = &m.entities[0].brushes.front().faces[5];
    ASSERT_EQ("skip", face->texture);

    EXPECT_TRUE(face->is_valid_texture_projection());
}

/**
 * Same as above but the texture scales are 0
 */
TEST(qbsp, InvalidTextureProjection2)
{
    const char *map = R"(
    // entity 0
    {
        "classname" "worldspawn"
        // brush 0
        {
            ( -64 -64 -16 ) ( -64 -63 -16 ) ( -64 -64 -15 ) +2butn [ 0 -1 0 0 ] [ 0 0 -1 0 ] 0 1 1
            ( 64 64 16 ) ( 64 64 17 ) ( 64 65 16 ) +2butn [ 0 1 0 0 ] [ 0 0 -1 0 ] 0 1 1
            ( -64 -64 -16 ) ( -64 -64 -15 ) ( -63 -64 -16 ) +2butn [ 1 0 0 0 ] [ 0 0 -1 0 ] 0 1 1
            ( 64 64 16 ) ( 65 64 16 ) ( 64 64 17 ) +2butn [ -1 0 0 0 ] [ 0 0 -1 0 ] 0 1 1
            ( 64 64 64 ) ( 64 65 64 ) ( 65 64 64 ) +2butn [ 1 0 0 -0 ] [ 0 -1 0 -0 ] -0 1 1
            ( -64 -64 -0 ) ( -63 -64 -0 ) ( -64 -63 -0 ) skip [ 0 0 0 0 ] [ 0 0 0 0 ] -0 0 0
        }
    }
    )";

    mapfile::map_file_t m;
    parser_t p(map, parser_source_location());
    m.parse(p);

    ASSERT_EQ(1, m.entities[0].brushes.size());

    const auto *face = &m.entities[0].brushes.front().faces[5];
    ASSERT_EQ("skip", face->texture);

    EXPECT_TRUE(face->is_valid_texture_projection());
}

/**
 * More realistic: *lava1 has tex vecs perpendicular to face
 */
TEST(qbsp, InvalidTextureProjection3)
{
    const char *map = R"(
    // entity 0
    {
        "classname" "worldspawn"
        "wad" "Q.wad"
        // brush 0
        {
            ( 512 512 64 ) ( 512 512 -0 ) ( 512 448 64 ) *04mwat1 [ 0 1 0 0 ] [ 0 0 -1 0 ] -0 1 1
            ( -0 448 -0 ) ( -0 512 -0 ) ( -0 448 64 ) *04mwat1 [ 0 -1 0 0 ] [ -0 -0 -1 0 ] -0 1 1
            ( 512 512 64 ) ( -0 512 64 ) ( 512 512 -0 ) *04mwat1 [ -1 0 0 0 ] [ 0 0 -1 0 ] -0 1 1
            ( -0 448 -0 ) ( -0 448 64 ) ( 512 448 -0 ) *lava1 [ 0 1 0 0 ] [ 0 0 -1 0 ] -0 1 1
            ( 512 512 64 ) ( 512 448 64 ) ( -0 512 64 ) *04mwat1 [ 1 0 0 0 ] [ 0 -1 0 0 ] -0 1 1
            ( -0 448 -0 ) ( 512 448 -0 ) ( -0 512 -0 ) *04mwat1 [ -1 0 0 0 ] [ -0 -1 -0 -0 ] -0 1 1
        }
    }
    )";

    mapfile::map_file_t m;
    parser_t p(map, parser_source_location());
    m.parse(p);

    ASSERT_EQ(1, m.entities[0].brushes.size());

    const auto *face = &m.entities[0].brushes.front().faces[3];
    ASSERT_EQ("*lava1", face->texture);

    EXPECT_TRUE(face->is_valid_texture_projection());
    EXPECT_THAT(get_current_test_log(),
        testing::Contains(
            "WARNING: unknown/unset location[line 11]: repairing invalid texture projection (\"*lava1\" near 0 448 0)\n"));
}

/**
 * *lava1 has a nan offset
 */
TEST(qbsp, InvalidTextureProjection4)
{
    const char *map = R"(
// entity 0
{
"mapversion" "220"
"classname" "worldspawn"
"wad" "C:/Users/Eric/Downloads/test.wad"
// brush 0
{
( 0 448 0 ) ( 0 512 0 ) ( 0 448 64 ) *04mwat1 [ 0 -1 0 0 ] [ -0 -0 -1 0 ] 0 1 1
( 0 448 0 ) ( 0 448 64 ) ( 512 448 0 ) *lava1 [ 1 0 0 nan ] [ 0 0 -1 0 ] 0 1 1
( 0 448 0 ) ( 512 448 0 ) ( 0 512 0 ) *04mwat1 [ -1 0 0 0 ] [ -0 -1 -0 0 ] 0 1 1
( 512 512 64 ) ( 512 448 64 ) ( 0 512 64 ) *04mwat1 [ 1 0 0 0 ] [ 0 -1 0 0 ] 0 1 1
( 512 512 64 ) ( 0 512 64 ) ( 512 512 0 ) *04mwat1 [ -1 0 0 0 ] [ 0 0 -1 0 ] 0 1 1
( 512 512 64 ) ( 512 512 0 ) ( 512 448 64 ) *04mwat1 [ 0 1 0 0 ] [ 0 0 -1 0 ] 0 1 1
}
}
    )";

    mapfile::map_file_t m;
    parser_t p(map, parser_source_location());
    m.parse(p);

    ASSERT_EQ(1, m.entities[0].brushes.size());

    const auto *face = &m.entities[0].brushes.front().faces[1];
    ASSERT_EQ("*lava1", face->texture);

    EXPECT_TRUE(face->is_valid_texture_projection());
    EXPECT_THAT(get_current_test_log(),
        testing::Contains(
            "WARNING: unknown/unset location[line 10]: repairing invalid texture projection (\"*lava1\" near 0 448 0)\n"));
}

TEST(winding, WindingArea)
{
    winding_t w(5);

    // poor test.. but at least checks that the colinear point is treated correctly
    w[0] = {0, 0, 0};
    w[1] = {0, 32, 0}; // colinear
    w[2] = {0, 64, 0};
    w[3] = {64, 64, 0};
    w[4] = {64, 0, 0};

    EXPECT_EQ(64.0f * 64.0f, w.area());
}

/**
 * checks that options are reset across tests.
 * set two random options and check that they don't carry over.
 */
TEST(testmapsQ1, optionsReset1)
{
    LoadTestmap("qbsp_simple_sealed.map", {"-noskip"});

    EXPECT_FALSE(qbsp_options.forcegoodtree.value());
    EXPECT_TRUE(qbsp_options.noskip.value());
}

TEST(testmapsQ1, optionsReset2)
{
    LoadTestmap("qbsp_simple_sealed.map", {"-forcegoodtree"});

    EXPECT_TRUE(qbsp_options.forcegoodtree.value());
    EXPECT_FALSE(qbsp_options.noskip.value());
}

/**
 * The brushes are touching but not intersecting, so ChopBrushes shouldn't change anything.
 */
TEST(testmapsQ1, chopNoChange)
{
    LoadTestmapQ1("qbsp_chop_no_change.map");

    // TODO: ideally we should check we get back the same brush pointers from ChopBrushes
}

class testmapsQ1SimpleSealed : public testing::TestWithParam<std::string>
{
};

INSTANTIATE_TEST_SUITE_P(
    , testmapsQ1SimpleSealed, testing::Values("qbsp_simple_sealed.map", "qbsp_simple_sealed_rotated.map"));

TEST_P(testmapsQ1SimpleSealed, test)
{
    const std::string &mapname = GetParam();

    const auto [bsp, bspx, prt] = LoadTestmapQ1(mapname);

    ASSERT_EQ(bsp.dleafs.size(), 2);

    ASSERT_EQ(bsp.dleafs[0].contents, CONTENTS_SOLID);
    ASSERT_EQ(bsp.dleafs[1].contents, CONTENTS_EMPTY);

    // just a hollow box
    ASSERT_EQ(bsp.dfaces.size(), 6);

    // no bspx lumps
    EXPECT_TRUE(bspx.empty());

    // check markfaces
    EXPECT_EQ(bsp.dleafs[0].nummarksurfaces, 0);
    EXPECT_EQ(bsp.dleafs[0].firstmarksurface, 0);

    EXPECT_EQ(bsp.dleafs[1].nummarksurfaces, 6);
    EXPECT_EQ(bsp.dleafs[1].firstmarksurface, 0);
    EXPECT_THAT(bsp.dleaffaces, testing::UnorderedElementsAre(0, 1, 2, 3, 4, 5));
}

TEST(testmapsQ1, simpleSealed2)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_simple_sealed2.map");

    ASSERT_EQ(bsp.dleafs.size(), 3);

    EXPECT_EQ(bsp.dleafs[0].contents, CONTENTS_SOLID);
    EXPECT_EQ(bsp.dleafs[1].contents, CONTENTS_EMPTY);
    EXPECT_EQ(bsp.dleafs[2].contents, CONTENTS_EMPTY);

    // L-shaped room
    // 2 ceiling + 2 floor + 6 wall faces
    EXPECT_EQ(bsp.dfaces.size(), 10);

    // get markfaces
    const qvec3d player_pos{-56, -96, 120};
    const qvec3d other_empty_leaf_pos{-71, -288, 102};
    auto *player_leaf = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], player_pos);
    auto *other_leaf = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], other_empty_leaf_pos);

    auto player_markfaces = Leaf_Markfaces(&bsp, player_leaf);
    auto other_markfaces = Leaf_Markfaces(&bsp, other_leaf);

    // other room's expected markfaces

    auto *other_floor = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], qvec3d(-80, -272, 64), qvec3d(0, 0, 1));
    auto *other_ceil = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], qvec3d(-80, -272, 192), qvec3d(0, 0, -1));
    auto *other_minus_x = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], qvec3d(-16, -272, 128), qvec3d(-1, 0, 0));
    auto *other_plus_x = BSP_FindFaceAtPoint(
        &bsp, &bsp.dmodels[0], qvec3d(-128, -272, 128), qvec3d(1, 0, 0)); // +X normal wall (extends into player leaf)
    auto *other_plus_y =
        BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], qvec3d(-64, -368, 128), qvec3d(0, 1, 0)); // back wall +Y normal

    EXPECT_THAT(other_markfaces,
        testing::UnorderedElementsAre(other_floor, other_ceil, other_minus_x, other_plus_x, other_plus_y));
}

TEST(testmapsQ1, q1FuncIllusionaryVisblocker)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_func_illusionary_visblocker.map", {});

    EXPECT_EQ(prt->portalleafs, 3);
    EXPECT_EQ(prt->portals.size(), 0);
}

TEST(testmapsQ1, q1FuncIllusionaryVisblockerInteractions)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_func_illusionary_visblocker_interactions.map", {});

    {
        SCOPED_TRACE("func_illusionary_visblocker and func_detail_illusionary");
        SCOPED_TRACE("should have 2 faces between");

        EXPECT_EQ(2, BSP_FindFacesAtPoint(&bsp, &bsp.dmodels[0], {-8, 16, 104}).size());
    }

    {
        SCOPED_TRACE("func_illusionary_visblocker and func_detail_illusionary (mirrorinside 1)");
        SCOPED_TRACE("should have 2 faces between");

        EXPECT_EQ(2, BSP_FindFacesAtPoint(&bsp, &bsp.dmodels[0], {136, 16, 104}).size());
    }

    {
        SCOPED_TRACE("func_illusionary_visblocker (mirrorinside 0) and func_detail_illusionary");
        SCOPED_TRACE("should have 1 or 2 faces between");

        EXPECT_THAT(BSP_FindFacesAtPoint(&bsp, &bsp.dmodels[0], {280, 16, 104}).size(),
            testing::AllOf(testing::Ge(1), testing::Le(2)));

        // make sure mirrorinside 0 works
        EXPECT_EQ(1, BSP_FindFacesAtPoint(&bsp, &bsp.dmodels[0], {280, -48, 104}).size());
    }

    {
        SCOPED_TRACE("func_illusionary_visblocker (mirrorinside 0) and func_detail_illusionary (mirrorinside 1)");
        SCOPED_TRACE("should have 1 or 2 faces between");

        EXPECT_THAT(BSP_FindFacesAtPoint(&bsp, &bsp.dmodels[0], {424, 16, 104}).size(),
            testing::AllOf(testing::Ge(1), testing::Le(2)));
    }

    {
        SCOPED_TRACE("func_illusionary_visblocker with a func_detail_fence block inside");
        SCOPED_TRACE("the fence should compile out as CONTENTS_SOLID");

        auto *fence_leaf = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], {552, -8, 24});

        EXPECT_EQ(fence_leaf->contents, CONTENTS_SOLID);
    }
}

TEST(testmapsQ1, simpleWorldspawnWorldspawn)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_simple_worldspawn_worldspawn.map", {"-tjunc", "rotate"});

    // 1 solid leaf
    // 5 empty leafs around the button
    ASSERT_EQ(bsp.dleafs.size(), 6);

    // 5 faces for the "button"
    // 9 faces for the room (6 + 3 extra for the floor splits)
    ASSERT_EQ(bsp.dfaces.size(), 14);

    int fan_faces = 0;
    int room_faces = 0;
    for (auto &face : bsp.dfaces) {
        const char *texname = Face_TextureName(&bsp, &face);
        if (!strcmp(texname, "orangestuff8")) {
            ++room_faces;
        } else if (!strcmp(texname, "+0fan")) {
            ++fan_faces;
        } else {
            FAIL();
        }
    }
    ASSERT_EQ(fan_faces, 5);
    ASSERT_EQ(room_faces, 9);
}

TEST(testmapsQ1, simpleWorldspawnDetailWall)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_simple_worldspawn_detail_wall.map");

    EXPECT_TRUE(prt.has_value());

    // 5 faces for the "button"
    // 6 faces for the room
    EXPECT_EQ(bsp.dfaces.size(), 11);

    const qvec3d button_pos = {16, -48, 104};
    auto *button_leaf = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], button_pos);

    EXPECT_EQ(button_leaf->contents, CONTENTS_SOLID);
    EXPECT_EQ(button_leaf, &bsp.dleafs[0]); // should be using shared solid leaf because it's func_detail_wall
}

TEST(testmapsQ1, simpleWorldspawnDetail)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_simple_worldspawn_detail.map", {"-tjunc", "rotate"});

    ASSERT_TRUE(prt.has_value());

    // 5 faces for the "button"
    // 9 faces for the room
    ASSERT_EQ(bsp.dfaces.size(), 14);

    // 6 for the box room
    // 5 for the "button"
    EXPECT_EQ(bsp.dnodes.size(), 11);

    // this is how many we get with ericw-tools-v0.18.1-32-g6660c5f-win64
    EXPECT_LE(bsp.dclipnodes.size(), 22);
}

TEST(testmapsQ1, simpleWorldspawnDetailIllusionary)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_simple_worldspawn_detail_illusionary.map");

    ASSERT_TRUE(prt.has_value());

    // 5 faces for the "button"
    // 6 faces for the room
    EXPECT_EQ(bsp.dfaces.size(), 11);

    // leaf/node counts
    EXPECT_EQ(11, bsp.dnodes.size()); // one node per face
    EXPECT_EQ(7, bsp.dleafs.size()); // shared solid leaf + 6 empty leafs inside the room

    // where the func_detail_illusionary sticks into the void
    const qvec3d illusionary_in_void{8, -40, 72};
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], illusionary_in_void)->contents);

    EXPECT_EQ(prt->portals.size(), 0);
    EXPECT_EQ(prt->portalleafs, 1);
}

TEST(testmapsQ1, simpleWorldspawnSky)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_simple_worldspawn_sky.map");

    ASSERT_TRUE(prt.has_value());

    // just a box with sky on the ceiling
    const auto textureToFace = MakeTextureToFaceMap(bsp);
    EXPECT_EQ(1, textureToFace.at("sky3").size());
    EXPECT_EQ(5, textureToFace.at("orangestuff8").size());

    // leaf/node counts
    // - we'd get 7 nodes if it's cut like a cube (solid outside), with 1 additional cut inside to divide sky / empty
    // - we'd get 11 if it's cut as the sky plane (1), then two open cubes (5 nodes each)
    // - can get in between values if it does some vertical cuts, then the sky plane, then other vertical cuts
    //
    // the 7 solution is better but the BSP heuristics won't help reach that one in this trivial test map
    EXPECT_GE(bsp.dnodes.size(), 7);
    EXPECT_LE(bsp.dnodes.size(), 11);
    EXPECT_EQ(3, bsp.dleafs.size()); // shared solid leaf + empty + sky

    // check contents
    const qvec3d player_pos{-88, -64, 120};
    const double inside_sky_z = 232;

    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], player_pos)->contents);

    // way above map is solid - sky should not fill outwards
    // (otherwise, if you had sky with a floor further up above it, it's not clear where the leafs would be divided, or
    // if the floor contents would turn to sky, etc.)
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], player_pos + qvec3d(0, 0, 500))->contents);

    EXPECT_EQ(CONTENTS_SKY,
        BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], qvec3d(player_pos[0], player_pos[1], inside_sky_z))->contents);

    EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], player_pos + qvec3d(500, 0, 0))->contents);
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], player_pos + qvec3d(-500, 0, 0))->contents);
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], player_pos + qvec3d(0, 500, 0))->contents);
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], player_pos + qvec3d(0, -500, 0))->contents);
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], player_pos + qvec3d(0, 0, -500))->contents);

    EXPECT_EQ(prt->portals.size(), 0);
    // FIXME: unsure what the expected number of visclusters is, does sky get one?

    EXPECT_EQ(12, bsp.dclipnodes.size());
}

TEST(testmapsQ1, bsp2)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_simple_worldspawn_sky.map", {"-bsp2"});
    EXPECT_EQ(&bspver_bsp2, bsp.loadversion);
}

TEST(testmapsQ1, bsp2rmq)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_simple_worldspawn_sky.map", {"-2psb"});
    EXPECT_EQ(&bspver_bsp2rmq, bsp.loadversion);
}

class testmapsQ1WaterDetailIllusionary : public testing::TestWithParam<std::string>
{
};

INSTANTIATE_TEST_SUITE_P(, testmapsQ1WaterDetailIllusionary,
    testing::Values("qbsp_water_detail_illusionary.map", "qbsp_water_detail_illusionary_mirrorinside.map"));

TEST_P(testmapsQ1WaterDetailIllusionary, test)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1(GetParam());

    ASSERT_TRUE(prt.has_value());

    const qvec3d inside_water_and_fence{-20, -52, 124};
    const qvec3d inside_fence{-20, -52, 172};

    EXPECT_EQ(BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], inside_water_and_fence)->contents, CONTENTS_WATER);
    EXPECT_EQ(BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], inside_fence)->contents, CONTENTS_EMPTY);

    const qvec3d underwater_face_pos{-40, -52, 124};
    const qvec3d above_face_pos{-40, -52, 172};

    // make sure the detail_illusionary face underwater isn't clipped away
    auto *underwater_face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], underwater_face_pos, {-1, 0, 0});
    auto *underwater_face_inner = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], underwater_face_pos, {1, 0, 0});

    auto *above_face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], above_face_pos, {-1, 0, 0});
    auto *above_face_inner = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], above_face_pos, {1, 0, 0});

    ASSERT_NE(nullptr, underwater_face);
    ASSERT_NE(nullptr, above_face);

    EXPECT_EQ(std::string("{trigger"), Face_TextureName(&bsp, underwater_face));
    EXPECT_EQ(std::string("{trigger"), Face_TextureName(&bsp, above_face));

    if (GetParam() == "qbsp_water_detail_illusionary_mirrorinside.map") {
        ASSERT_NE(underwater_face_inner, nullptr);
        ASSERT_NE(above_face_inner, nullptr);

        EXPECT_EQ(std::string("{trigger"), Face_TextureName(&bsp, underwater_face_inner));
        EXPECT_EQ(std::string("{trigger"), Face_TextureName(&bsp, above_face_inner));
    } else {
        EXPECT_EQ(underwater_face_inner, nullptr);
        EXPECT_EQ(above_face_inner, nullptr);
    }
}

TEST(testmapsQ1, bmodelMirrorinsideWithLiquid)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_bmodel_mirrorinside_with_liquid.map");

    ASSERT_TRUE(prt.has_value());

    const qvec3d model1_fenceface{-16, -56, 168};
    const qvec3d model2_waterface{-16, -120, 168};

    EXPECT_EQ(2, BSP_FindFacesAtPoint(&bsp, &bsp.dmodels[1], model1_fenceface).size());
    EXPECT_EQ(2, BSP_FindFacesAtPoint(&bsp, &bsp.dmodels[2], model2_waterface).size());

    // both bmodels should be CONTENTS_SOLID in all hulls
    for (int model_idx = 1; model_idx <= 2; ++model_idx) {
        for (int hull = 0; hull <= 2; ++hull) {
            auto &model = bsp.dmodels[model_idx];

            SCOPED_TRACE(fmt::format("model: {} hull: {}", model_idx, hull));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, {hull}, &model, (model.mins + model.maxs) / 2));
        }
    }
}

TEST(testmapsQ1, bmodelLiquid)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_bmodel_liquid.map", {"-bmodelcontents"});
    ASSERT_TRUE(prt.has_value());

    // nonsolid brushes don't show up in clipping hulls. so 6 for the box room in hull1, and 6 for hull2.
    ASSERT_EQ(12, bsp.dclipnodes.size());

    const auto inside_water = qvec3d{8, -120, 184};
    EXPECT_EQ(CONTENTS_WATER, BSP_FindContentsAtPoint(&bsp, {0}, &bsp.dmodels[1], inside_water));

    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, {1}, &bsp.dmodels[1], inside_water));
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, {2}, &bsp.dmodels[1], inside_water));
}

TEST(testmapsQ1, liquidMirrorinsideOff)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_liquid_mirrorinside_off.map");
    ASSERT_TRUE(prt.has_value());

    // normally there would be 2 faces, but with _mirrorinside 0 we should get only the upwards-pointing one
    EXPECT_TRUE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels.at(0), {-52, -56, 8}, {0, 0, 1}));
    EXPECT_FALSE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels.at(0), {-52, -56, 8}, {0, 0, -1}));
}

TEST(testmapsQ1, noclipfaces)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_noclipfaces.map");

    ASSERT_TRUE(prt.has_value());

    ASSERT_EQ(bsp.dfaces.size(), 2);

    // TODO: contents should be empty in hull0 because it's func_detail_illusionary

    for (auto &face : bsp.dfaces) {
        ASSERT_EQ(std::string("{trigger"), Face_TextureName(&bsp, &face));
    }

    EXPECT_EQ(prt->portals.size(), 0);
    EXPECT_EQ(prt->portalleafs, 1);
}

class testmapsQ1NoclipfacesJunction : public testing::TestWithParam<std::string>
{
};

INSTANTIATE_TEST_SUITE_P(
    , testmapsQ1NoclipfacesJunction, testing::Values("qbsp_noclipfaces_junction.map", "q2_noclipfaces_junction.map"));

/**
 * _noclipfaces 1 detail_fence meeting a _noclipfaces 0 one.
 *
 * Currently, to simplify the implementation, we're treating that the same as if both had _noclipfaces 1
 */
TEST_P(testmapsQ1NoclipfacesJunction, noclipfacesJunction)
{
    const std::string &map = GetParam();

    const bool q2 = (map.find("q2") == 0);

    const auto [bsp, bspx, prt] = q2 ? LoadTestmapQ2(map) : LoadTestmapQ1(map);

    EXPECT_EQ(bsp.dfaces.size(), 12);

    const qvec3d portal_pos{96, 56, 32};

    auto *pos_x = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], portal_pos, {1, 0, 0});
    auto *neg_x = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], portal_pos, {-1, 0, 0});

    ASSERT_NE(pos_x, nullptr);
    ASSERT_NE(neg_x, nullptr);

    if (q2) {
        EXPECT_EQ(std::string("e1u1/wndow1_2"), Face_TextureName(&bsp, pos_x));
        EXPECT_EQ(std::string("e1u1/window1"), Face_TextureName(&bsp, neg_x));
    } else {
        EXPECT_EQ(std::string("{trigger"), Face_TextureName(&bsp, pos_x));
        EXPECT_EQ(std::string("blood1"), Face_TextureName(&bsp, neg_x));
    }
}

/**
 * Same as previous test, but the T shaped brush entity has _mirrorinside
 */
TEST(testmapsQ1, noclipfacesMirrorinside)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_noclipfaces_mirrorinside.map");

    ASSERT_TRUE(prt.has_value());

    ASSERT_EQ(bsp.dfaces.size(), 4);

    // TODO: contents should be empty in hull0 because it's func_detail_illusionary

    for (auto &face : bsp.dfaces) {
        ASSERT_EQ(std::string("{trigger"), Face_TextureName(&bsp, &face));
    }

    EXPECT_EQ(prt->portals.size(), 0);
    EXPECT_EQ(prt->portalleafs, 1);
}

TEST(testmapsQ1, detailIllusionaryIntersecting)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_detail_illusionary_intersecting.map", {"-tjunc", "rotate"});

    ASSERT_TRUE(prt.has_value());

    // sides: 3*4 = 12
    // top: 3 (4 with new tjunc code that prefers more faces over 0-area tris)
    // bottom: 3 (4 with new tjunc code that prefers more faces over 0-area tris)
    EXPECT_GE(bsp.dfaces.size(), 18);
    EXPECT_LE(bsp.dfaces.size(), 20);

    for (auto &face : bsp.dfaces) {
        EXPECT_EQ(std::string("{trigger"), Face_TextureName(&bsp, &face));
    }

    // top of cross
    EXPECT_EQ(1, BSP_FindFacesAtPoint(&bsp, &bsp.dmodels[0], qvec3d(-58, -50, 120), qvec3d(0, 0, 1)).size());

    // interior face that should be clipped away
    EXPECT_EQ(0, BSP_FindFacesAtPoint(&bsp, &bsp.dmodels[0], qvec3d(-58, -52, 116), qvec3d(0, -1, 0)).size());

    EXPECT_EQ(prt->portals.size(), 0);
    EXPECT_EQ(prt->portalleafs, 1);
}

TEST(testmapsQ1, detailIllusionaryNoclipfacesIntersecting)
{
    const auto [bsp, bspx, prt] =
        LoadTestmapQ1("qbsp_detail_illusionary_noclipfaces_intersecting.map", {"-tjunc", "rotate"});

    ASSERT_TRUE(prt.has_value());

    for (auto &face : bsp.dfaces) {
        EXPECT_EQ(std::string("{trigger"), Face_TextureName(&bsp, &face));
    }

    // top of cross has 2 faces Z-fighting, because we disabled clipping
    // (with qbsp3 method, there won't ever be z-fighting since we only ever generate 1 face per portal)
    size_t faces_at_top = BSP_FindFacesAtPoint(&bsp, &bsp.dmodels[0], qvec3d(-58, -50, 120), qvec3d(0, 0, 1)).size();
    EXPECT_GE(faces_at_top, 1);
    EXPECT_LE(faces_at_top, 2);

    // interior face not clipped away
    EXPECT_EQ(1, BSP_FindFacesAtPoint(&bsp, &bsp.dmodels[0], qvec3d(-58, -52, 116), qvec3d(0, -1, 0)).size());

    EXPECT_EQ(prt->portals.size(), 0);
    EXPECT_EQ(prt->portalleafs, 1);
}

TEST(testmapsQ1, detailNonSealing)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_detail_non_sealing.map");

    EXPECT_FALSE(prt.has_value());
}

TEST(testmapsQ1, sealingContents)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_sealing_contents.map");

    EXPECT_TRUE(prt.has_value());
}

TEST(testmapsQ1, detailTouchingWater)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_detail_touching_water.map");

    EXPECT_TRUE(prt.has_value());
}

TEST(testmapsQ1, detailDoesntRemoveWorldNodes)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_detail_doesnt_remove_world_nodes.map");

    ASSERT_TRUE(prt.has_value());

    {
        // check for a face under the start pos
        const qvec3d floor_under_start{-56, -72, 64};
        auto *floor_under_start_face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], floor_under_start, {0, 0, 1});
        EXPECT_NE(nullptr, floor_under_start_face);
    }

    {
        // floor face should be clipped away by detail
        const qvec3d floor_inside_detail{64, -72, 64};
        auto *floor_inside_detail_face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], floor_inside_detail, {0, 0, 1});
        EXPECT_EQ(nullptr, floor_inside_detail_face);
    }

    // make sure the detail face exists
    EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], {32, -72, 136}, {-1, 0, 0}));

    {
        // but the sturctural nodes/leafs should not be clipped away by detail
        const qvec3d covered_by_detail{48, -88, 128};
        auto *covered_by_detail_node = BSP_FindNodeAtPoint(&bsp, &bsp.dmodels[0], covered_by_detail, {-1, 0, 0});
        EXPECT_NE(nullptr, covered_by_detail_node);
    }
}

TEST(testmapsQ1, merge)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_merge.map");

    ASSERT_FALSE(prt.has_value());
    ASSERT_GE(bsp.dfaces.size(), 6);

    // BrushBSP does a split through the middle first to keep the BSP balanced, which prevents
    // two of the side face from being merged
    ASSERT_LE(bsp.dfaces.size(), 8);

    const auto exp_bounds = aabb3d{{48, 0, 96}, {224, 96, 96}};

    auto *top_face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], {48, 0, 96}, {0, 0, 1});
    const auto top_winding = Face_Winding(&bsp, top_face);

    EXPECT_EQ(top_winding.bounds().mins(), exp_bounds.mins());
    EXPECT_EQ(top_winding.bounds().maxs(), exp_bounds.maxs());
}

TEST(testmapsQ1, tjuncManySidedFace)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_tjunc_many_sided_face.map", {"-tjunc", "rotate"});

    ASSERT_TRUE(prt.has_value());

    std::map<qvec3d, std::vector<const mface_t *>> faces_by_normal;
    for (auto &face : bsp.dfaces) {
        faces_by_normal[Face_Normal(&bsp, &face)].push_back(&face);
    }

    ASSERT_EQ(6, faces_by_normal.size());

    const std::vector<const mface_t *> &floor_faces = faces_by_normal.at({0, 0, 1});

    // the floor has a 0.1 texture scale, so it gets subdivided into many small faces
    EXPECT_EQ(15 * 15, floor_faces.size());
    for (auto *face : floor_faces) {
        // these should all be <= 6 sided
        EXPECT_LE(face->numedges, 6);
    }

    // the ceiling gets split into 2 faces because fixing T-Junctions with all of the
    // wall sections exceeds the max vertices per face limit
    const std::vector<const mface_t *> &ceiling_faces = faces_by_normal.at({0, 0, -1});
    ASSERT_EQ(2, ceiling_faces.size());

    for (auto *face : ceiling_faces) {
        // these should all be <= 64 sided
        EXPECT_LE(face->numedges, 64);
    }

    // ceiling faces: one is 0 area (it's just repairing a bunch of tjuncs)
    auto ceiling_winding0 = Face_Winding(&bsp, ceiling_faces[0]);
    auto ceiling_winding1 = Face_Winding(&bsp, ceiling_faces[1]);

    float w0_area = ceiling_winding0.area();
    float w1_area = ceiling_winding1.area();

    if (w0_area > w1_area) {
        EXPECT_EQ(320 * 320, w0_area);
        EXPECT_EQ(0, w1_area);
    } else {
        EXPECT_EQ(0, w0_area);
        EXPECT_EQ(320 * 320, w1_area);
    }
}

TEST(testmapsQ1, tjuncManySidedFaceMaxedges0)
{
    // same as above, but -maxedges 0 allows the ceiling to be >64 sides so it can be just 1 face
    const auto [bsp, bspx, prt] =
        LoadTestmapQ1("qbsp_tjunc_many_sided_face.map", {"-tjunc", "rotate", "-maxedges", "0"});

    std::map<qvec3d, std::vector<const mface_t *>> faces_by_normal;
    for (auto &face : bsp.dfaces) {
        faces_by_normal[Face_Normal(&bsp, &face)].push_back(&face);
    }

    const std::vector<const mface_t *> &ceiling_faces = faces_by_normal.at({0, 0, -1});
    ASSERT_EQ(1, ceiling_faces.size());
    EXPECT_GT(ceiling_faces[0]->numedges, 64);
}

TEST(testmapsQ1, tjuncManySidedFaceSky)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_tjunc_many_sided_sky.map", {"-tjunc", "rotate"});

    for (auto &face : bsp.dfaces) {
        EXPECT_LE(face.numedges, 64);
    }
}

TEST(testmapsQ1, tjuncManySidedFaceSkyWithDefaultTjuncMode)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_tjunc_many_sided_sky.map", {});

    for (auto &face : bsp.dfaces) {
        EXPECT_LE(face.numedges, 64);
    }
}

TEST(testmapsQ1, manySidedFace)
{
    // FIXME: 360 sided cylinder is really slow to compile
    GTEST_SKIP();

    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_many_sided_face.map", {});

    for (auto &face : bsp.dfaces) {
        EXPECT_LE(face.numedges, 64);
    }
}

TEST(testmapsQ1, tjuncAngledFace)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_tjunc_angled_face.map");
    CheckFilled(bsp);

    auto faces = FacesWithTextureName(bsp, "bolt6");
    ASSERT_EQ(faces.size(), 1);

    auto *bolt6_face = faces.at(0);
    EXPECT_EQ(bolt6_face->numedges, 5);
}

/**
 * Because it comes second, the sbutt2 brush should "win" in clipping against the floor,
 * in both a worldspawn test case, as well as a func_wall.
 */
TEST(testmapsQ1, brushClippingOrder)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_brush_clipping_order.map", {"-tjunc", "rotate"});

    ASSERT_TRUE(prt.has_value());

    const qvec3d world_button{-8, -8, 16};
    const qvec3d func_wall_button{152, -8, 16};

    // 0 = world, 1 = func_wall
    ASSERT_EQ(2, bsp.dmodels.size());

    ASSERT_EQ(20, bsp.dfaces.size());

    ASSERT_EQ(10, bsp.dmodels[0].numfaces); // 5 faces for the sides + bottom, 5 faces for the top
    ASSERT_EQ(10, bsp.dmodels[1].numfaces); // (same on worldspawn and func_wall)

    auto *world_button_face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], world_button, {0, 0, 1});
    ASSERT_NE(nullptr, world_button_face);
    ASSERT_EQ(std::string("sbutt2"), Face_TextureName(&bsp, world_button_face));

    auto *func_wall_button_face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[1], func_wall_button, {0, 0, 1});
    ASSERT_NE(nullptr, func_wall_button_face);
    ASSERT_EQ(std::string("sbutt2"), Face_TextureName(&bsp, func_wall_button_face));
}

class testmapsQ1Origin : public testing::TestWithParam<std::string>
{
};

INSTANTIATE_TEST_SUITE_P(, testmapsQ1Origin, testing::Values("qbsp_origin.map", "qbsp_hiprotate.map"));

/**
 * Box room with a rotating fan (just a cube). Works in a mod with hiprotate - AD, Quoth, etc.
 */
TEST_P(testmapsQ1Origin, origin)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1(GetParam());

    ASSERT_TRUE(prt.has_value());

    // 0 = world, 1 = rotate_object
    ASSERT_EQ(2, bsp.dmodels.size());

    // check that the origin brush didn't clip away any solid faces, or generate faces
    ASSERT_EQ(6, bsp.dmodels[1].numfaces);

    // FIXME: should the origin brush update the dmodel's origin too?
    ASSERT_EQ(qvec3f(0, 0, 0), bsp.dmodels[1].origin);

    // check that the origin brush updated the entity lump
    auto ents = EntData_Parse(bsp);
    auto it = std::find_if(ents.begin(), ents.end(),
        [](const entdict_t &dict) -> bool { return dict.get("classname") == "rotate_object"; });

    ASSERT_NE(it, ents.end());
    EXPECT_EQ(it->get("origin"), "216 -216 340");
}

TEST(testmapsQ1, simple)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_simple.map");

    ASSERT_FALSE(prt.has_value());
}

/**
 * Just a solid cuboid
 */
TEST(testmapsQ1, cube)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_cube.map");

    ASSERT_FALSE(prt.has_value());

    const aabb3f cube_bounds{{32, -240, 80}, {80, -144, 112}};

    EXPECT_EQ(bsp.dedges.size(), 13); // index 0 is reserved, and the cube has 12 edges

    ASSERT_EQ(7, bsp.dleafs.size());

    // check the solid leaf
    auto &solid_leaf = bsp.dleafs[0];
    EXPECT_EQ(solid_leaf.mins, qvec3f(0, 0, 0));
    EXPECT_EQ(solid_leaf.maxs, qvec3f(0, 0, 0));

    // check the empty leafs
    for (int i = 1; i < 7; ++i) {
        SCOPED_TRACE(fmt::format("leaf {}", i));

        auto &leaf = bsp.dleafs[i];
        EXPECT_EQ(CONTENTS_EMPTY, leaf.contents);

        EXPECT_EQ(1, leaf.nummarksurfaces);
    }

    ASSERT_EQ(6, bsp.dfaces.size());

    // node bounds
    auto cube_bounds_grown = cube_bounds.grow(24);

    auto &headnode = bsp.dnodes[bsp.dmodels[0].headnode[0]];
    EXPECT_EQ(cube_bounds_grown.mins(), headnode.mins);
    EXPECT_EQ(cube_bounds_grown.maxs(), headnode.maxs);

    // model bounds are shrunk by 1 unit on each side for some reason
    EXPECT_EQ(cube_bounds.grow(-1).mins(), bsp.dmodels[0].mins);
    EXPECT_EQ(cube_bounds.grow(-1).maxs(), bsp.dmodels[0].maxs);

    EXPECT_EQ(6, bsp.dnodes.size());

    EXPECT_EQ(12, bsp.dclipnodes.size());
}

TEST(testmapsQ1, cubeCaseInsensitive)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_cube_case_insensitive.map");

    ASSERT_EQ(6, bsp.dfaces.size());
    for (const auto &dface : bsp.dfaces) {
        // the case from the .wad is used, not the case from the .map
        ASSERT_EQ(Face_TextureNameView(&bsp, &dface), "orangestuff8");
    }
}

/**
 * Two solid cuboids touching along one edge
 */
TEST(testmapsQ1, cubes)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_cubes.map");

    // 1 + 12 for cube A + 13 for cube B.
    // for the "four way" vertical edge, two of the faces can share an edge on cube A, but this blocks any further
    // sharing on that edge in cube B.
    EXPECT_EQ(bsp.dedges.size(), 26);
}

class testmapsQ1ClipFuncWallTest : public testing::TestWithParam<std::string>
{
};

INSTANTIATE_TEST_SUITE_P(
    , testmapsQ1ClipFuncWallTest, testing::Values("q1_clip_func_wall.map", "q1_clip_and_solid_func_wall.map"));

/**
 * Ensure submodels that are all "clip" get bounds set correctly
 */
TEST_P(testmapsQ1ClipFuncWallTest, testBounds)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1(GetParam());

    ASSERT_TRUE(prt.has_value());

    const aabb3f cube_bounds{{64, 64, 48}, {128, 128, 80}};

    ASSERT_EQ(2, bsp.dmodels.size());

    // node bounds
    auto &headnode = bsp.dnodes[bsp.dmodels[1].headnode[0]];
    EXPECT_EQ(cube_bounds.grow(24).mins(), headnode.mins);
    EXPECT_EQ(cube_bounds.grow(24).maxs(), headnode.maxs);

    // model bounds are shrunk by 1 unit on each side for some reason
    EXPECT_EQ(cube_bounds.grow(-1).mins(), bsp.dmodels[1].mins);
    EXPECT_EQ(cube_bounds.grow(-1).maxs(), bsp.dmodels[1].maxs);
}

/**
 * Lots of features in one map, more for testing in game than automated testing
 */
TEST(testmapsQ1, features)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbspfeatures.map");

    ASSERT_TRUE(prt.has_value());

    EXPECT_EQ(bsp.loadversion, &bspver_q1);
}

TEST(testmapsQ1, detailWallTjuncs)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_detail_wall.map");

    ASSERT_TRUE(prt.has_value());
    EXPECT_EQ(bsp.loadversion, &bspver_q1);

    const auto behind_pillar = qvec3d(-160, -140, 120);
    auto *face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], behind_pillar, qvec3d(1, 0, 0));
    ASSERT_TRUE(face);

    SCOPED_TRACE("func_detail_wall should not generate extra tjunctions on structural faces");
    auto w = Face_Winding(&bsp, face);
    EXPECT_EQ(w.size(), 5);
}

TEST(testmapsQ1, detailWallIntersectingDetail)
{
    GTEST_SKIP();

    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_detail_wall_intersecting_detail.map");

    const auto *left_face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], {-152, -192, 160}, {1, 0, 0});
    const auto *under_detail_wall_face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], {-152, -176, 160}, {1, 0, 0});
    const auto *right_face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], {-152, -152, 160}, {1, 0, 0});

    EXPECT_NE(left_face, nullptr);
    EXPECT_NE(under_detail_wall_face, nullptr);
    EXPECT_NE(right_face, nullptr);

    EXPECT_EQ(left_face, under_detail_wall_face);
    EXPECT_EQ(left_face, right_face);
}

bool PortalMatcher(const prtfile_winding_t &a, const prtfile_winding_t &b)
{
    return a.undirectional_equal(b);
}

TEST(testmapsQ1, qbspFuncDetailVariousTypes)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_func_detail.map");

    ASSERT_TRUE(prt.has_value());
    EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);

    EXPECT_EQ(1, bsp.dmodels.size());

    const qvec3d in_func_detail{56, -56, 120};
    const qvec3d in_func_detail_wall{56, -136, 120};
    const qvec3d in_func_detail_illusionary{56, -216, 120};
    const qvec3d in_func_detail_illusionary_mirrorinside{56, -296, 120};

    // const double floor_z = 96;

    // detail clips away world faces, others don't
    EXPECT_EQ(nullptr, BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], in_func_detail - qvec3d(0, 0, 24), {0, 0, 1}));
    EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], in_func_detail_wall - qvec3d(0, 0, 24), {0, 0, 1}));
    EXPECT_NE(
        nullptr, BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], in_func_detail_illusionary - qvec3d(0, 0, 24), {0, 0, 1}));
    EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0],
                           in_func_detail_illusionary_mirrorinside - qvec3d(0, 0, 24), {0, 0, 1}));

    // check for correct contents
    auto *detail_leaf = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], in_func_detail);
    auto *detail_wall_leaf = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], in_func_detail_wall);
    auto *detail_illusionary_leaf = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], in_func_detail_illusionary);
    auto *detail_illusionary_mirrorinside_leaf =
        BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], in_func_detail_illusionary_mirrorinside);

    EXPECT_EQ(CONTENTS_SOLID, detail_leaf->contents);
    EXPECT_EQ(CONTENTS_SOLID, detail_wall_leaf->contents);
    EXPECT_EQ(CONTENTS_EMPTY, detail_illusionary_leaf->contents);
    EXPECT_EQ(CONTENTS_EMPTY, detail_illusionary_mirrorinside_leaf->contents);

    // portals

    ASSERT_EQ(2, prt->portals.size());

    const auto p0 = prtfile_winding_t{{-160, -8, 352}, {56, -8, 352}, {56, -8, 96}, {-160, -8, 96}};
    const auto p1 = p0.translate({232, 0, 0});

    EXPECT_TRUE(((PortalMatcher(prt->portals[0].winding, p0) && PortalMatcher(prt->portals[1].winding, p1)) ||
                 (PortalMatcher(prt->portals[0].winding, p1) && PortalMatcher(prt->portals[1].winding, p0))));

    EXPECT_EQ(prt->portalleafs, 3);
    EXPECT_GT(prt->portalleafs_real, 3);
}

TEST(testmapsQ1, detailFence)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_detail_fence.map");

    ASSERT_TRUE(prt.has_value());
    EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);

    const auto in_detail_fence = qvec3d(120, -72, 104);
    auto extflags = LoadExtendedContentFlags(bsp.file, &bsp);

    EXPECT_EQ(bsp.dleafs.size(), extflags.size());

    const auto *detail_fence_leaf = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], in_detail_fence);
    int leafnum = BSP_GetLeafNum(&bsp, detail_fence_leaf);

    // check the extended contents
    EXPECT_EQ(detail_fence_leaf->contents, CONTENTS_SOLID);
    // due to FixupDetailFence, we move the marksurfaces out to a neighbour that will actually render them
    EXPECT_EQ(detail_fence_leaf->nummarksurfaces, 0);

    contentflags_t detail_fence_leaf_flags = extflags[leafnum];
    EXPECT_EQ(detail_fence_leaf_flags.flags,
        EWT_VISCONTENTS_WINDOW | EWT_CFLAG_DETAIL | EWT_CFLAG_TRANSLUCENT | EWT_CFLAG_MIRROR_INSIDE_SET);

    // grab a random face inside the detail_fence - we should find it inside the player start leaf's markfaces list
    const auto back_of_pillar_pos = qvec3d(176, -32, 120);
    auto *back_of_pillar_face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], back_of_pillar_pos);

    // check the player start leaf
    const auto player_start_pos = qvec3d(-56, -96, 120);
    const auto *player_start_leaf = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], player_start_pos);
    EXPECT_EQ(player_start_leaf->contents, CONTENTS_EMPTY);
    auto markfaces = Leaf_Markfaces(&bsp, player_start_leaf);
    EXPECT_THAT(markfaces, testing::Contains(back_of_pillar_face));
    // check that its bounds were extended to encompass the faces inside the func_detail_fence -
    // they're using the player start leaf as "storage".
    EXPECT_EQ(qvec3f(-128, -320, 64), player_start_leaf->mins);
    EXPECT_EQ(qvec3f(224, 16, 192), player_start_leaf->maxs);

    // check the cubby off to the side - it _shouldn't_ have got the back_of_pillar_face added to its marksurfaces
    // (make sure the flood fill in FixupDetailFence() isn't propagating them excessively)
    const auto cubby_pos = qvec3d(-176, -288, 96);
    const auto *cubby_leaf = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], cubby_pos);
    EXPECT_EQ(cubby_leaf->contents, CONTENTS_EMPTY);
    auto cubby_leaf_markfaces = Leaf_Markfaces(&bsp, cubby_leaf);
    EXPECT_THAT(cubby_leaf_markfaces, testing::Not(testing::Contains(back_of_pillar_face)));
}

TEST(testmapsQ1, detailFence2)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_detail_fence2.map");

    // similar to above.. this one repro's an issue where the "faces inside the func_detail_fence volume" get
    // added to a leaf that can get frustum culled, so we expand the bounds.

    const aabb3f func_detail_fence_box = aabb3f({-80, -192, -48}, {-16, -48, 64});

    // grab a random face inside the detail_fence
    const auto in_fence_pos = qvec3d(-80, -104, 8);
    auto *in_fence_face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], in_fence_pos);

    // find the "storage leaf", that is an empty leaf that has in_fence_face in its marksurfaces
    const mleaf_t *storage_leaf = nullptr;
    for (const mleaf_t &l : bsp.dleafs) {
        auto markfaces = Leaf_Markfaces(&bsp, &l);
        if (l.contents != CONTENTS_EMPTY) {
            continue;
        }
        if (std::ranges::find(markfaces, in_fence_face) != markfaces.end()) {
            storage_leaf = &l;
            break;
        }
    }

    ASSERT_NE(nullptr, storage_leaf);

    const aabb3f storage_leaf_bounds = aabb3f(storage_leaf->mins, storage_leaf->maxs);

    SCOPED_TRACE(testing::Message() << "storage_leaf_bounds: " << storage_leaf_bounds
                                    << " func_detail_fence_box: " << func_detail_fence_box);
    ASSERT_TRUE(storage_leaf_bounds.contains(func_detail_fence_box));
}

// corner case for FixupDetailFence; detail_fence brush but no faces inside to propagate
// (broken in 2.0.0-alpha11, produced infinite mins/maxs)
TEST(testmapsQ1, detailFence3)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_detail_fence3.map");
    EXPECT_TRUE(prt);

    int headnode = bsp.dmodels[0].headnode[0];
    const bsp2_dnode_t *node = BSP_GetNode(&bsp, headnode);

    EXPECT_EQ(qvec3f(-120, -312, -72), node->mins);
    EXPECT_EQ(qvec3f(232, 104, 344), node->maxs);
}

// ERICW #15 (NEW_1013): the marksurfaces lump was written in a different order on every run of the same qbsp, on the
// six maps with a func_detail_fence in them. The fence fixup used a `std::set<face_t *>`, which iterates in the order of
// the faces' addresses; the faces' addresses change from run to run. The leaf's face SET was always the same, so this
// asserts the sequence: every compile of one map, with the heap in a different state each time, writes the same
// leaves and the same marksurfaces, byte for byte.
namespace
{
struct marksurfaces_snapshot_t
{
    std::vector<uint32_t> leaffaces;
    std::vector<std::array<int64_t, 3>> leafs; // contents, firstmarksurface, nummarksurfaces
    size_t faces = 0;
    bool any_leaf_lists_a_face_twice = false;
};

marksurfaces_snapshot_t CompileAndSnapshotMarksurfaces(const char *map, const std::vector<std::string> &args)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1(map, args);
    marksurfaces_snapshot_t result;
    result.leaffaces.assign(bsp.dleaffaces.begin(), bsp.dleaffaces.end());
    result.faces = bsp.dfaces.size();
    for (const auto &leaf : bsp.dleafs) {
        result.leafs.push_back({leaf.contents, leaf.firstmarksurface, leaf.nummarksurfaces});
        std::vector<uint32_t> own(result.leaffaces.begin() + leaf.firstmarksurface,
            result.leaffaces.begin() + leaf.firstmarksurface + leaf.nummarksurfaces);
        std::ranges::sort(own);
        if (std::ranges::adjacent_find(own) != own.end())
            result.any_leaf_lists_a_face_twice = true;
    }
    return result;
}

void ExpectMarksurfacesStableAcrossCompiles(const char *map, const std::vector<std::string> &args = {})
{
    std::string trace = map;
    for (const auto &arg : args)
        trace += " " + arg;
    SCOPED_TRACE(trace);

    // Live allocations kept between the compiles move where the next compile's faces land. Without them a second
    // compile in one process can reuse the first one's addresses and look stable by accident.
    std::vector<std::unique_ptr<char[]>> ballast;

    const auto first = CompileAndSnapshotMarksurfaces(map, args);
    EXPECT_FALSE(first.leaffaces.empty());
    EXPECT_FALSE(first.any_leaf_lists_a_face_twice);

    for (size_t round = 1; round <= 3; ++round) {
        for (size_t i = 0; i < 97 * round; ++i) {
            ballast.push_back(std::make_unique<char[]>(16 + (i * 37 * round) % 1500));
        }

        const auto again = CompileAndSnapshotMarksurfaces(map, args);
        EXPECT_EQ(first.faces, again.faces) << "round " << round;
        EXPECT_EQ(first.leafs, again.leafs) << "round " << round;
        EXPECT_EQ(first.leaffaces, again.leaffaces) << "round " << round;
        EXPECT_FALSE(again.any_leaf_lists_a_face_twice) << "round " << round;
    }
}
} // namespace

TEST(testmapsQ1, marksurfacesOrderIsStableDetailFence)
{
    ExpectMarksurfacesStableAcrossCompiles("q1_detail_fence.map");
    ExpectMarksurfacesStableAcrossCompiles("q1_detail_fence2.map");
    ExpectMarksurfacesStableAcrossCompiles("q1_detail_fence2_onlyents.map");
}

TEST(testmapsQ1, marksurfacesOrderIsStableManyFences)
{
    // the other three of the six maps of ERICW #15: several fences, several clusters
    ExpectMarksurfacesStableAcrossCompiles("q1_hull1_content_types.map");
    ExpectMarksurfacesStableAcrossCompiles("q1_tjunc_matrix.map");
    ExpectMarksurfacesStableAcrossCompiles("qbspfeatures.map");
}

TEST(testmapsQ1, marksurfacesOrderIsStableOtherFormatsAndTrees)
{
    // the order does not depend on the BSP format written or on the tree builder
    ExpectMarksurfacesStableAcrossCompiles("q1_detail_fence.map", {"-bsp2"});
    ExpectMarksurfacesStableAcrossCompiles("q1_detail_fence.map", {"-2psb"});
    ExpectMarksurfacesStableAcrossCompiles("q1_detail_fence2.map", {"-forcegoodtree"});
    ExpectMarksurfacesStableAcrossCompiles("q1_tjunc_matrix.map", {"-forcegoodtree"});
}

TEST(testmapsQ1, marksurfacesOrderIsStableControl)
{
    // maps with no func_detail_fence were always stable; they must stay so
    ExpectMarksurfacesStableAcrossCompiles("q1_bmodel_liquid.map");
    ExpectMarksurfacesStableAcrossCompiles("q1_brushbsp_sub002_crossing_fins.map");
}

TEST(testmapsQ1, detailFenceWithoutExtendedContents)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_detail_fence.map", {"-noextendedcontentflags"});

    const auto in_detail_fence = qvec3d(120, -72, 104);

    // the file doesn't exist, but we still get back an emulated version
    auto extflags = LoadExtendedContentFlags(bsp.file, &bsp);
    EXPECT_EQ(bsp.dleafs.size(), extflags.size());

    const auto *detail_fence_leaf = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], in_detail_fence);
    int leafnum = BSP_GetLeafNum(&bsp, detail_fence_leaf);

    // check the basic and extended contents
    EXPECT_EQ(detail_fence_leaf->contents, CONTENTS_SOLID);

    contentflags_t detail_fence_leaf_flags = extflags[leafnum];
    EXPECT_EQ(detail_fence_leaf_flags.flags, EWT_VISCONTENTS_SOLID);
}

TEST(testmapsQ1, angledBrush)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_angled_brush.map");

    ASSERT_TRUE(prt.has_value());
    EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);

    EXPECT_EQ(1, bsp.dmodels.size());
    // tilted cuboid floating in a box room, so shared solid leaf + 6 empty leafs around the cube
    EXPECT_EQ(6 + 1, bsp.dleafs.size());
}

TEST(testmapsQ1, sealingPointEntityOnOutside)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_sealing_point_entity_on_outside.map");

    ASSERT_TRUE(prt.has_value());
}

TEST(testmapsQ1, sealingHull1Onnode)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_sealing_hull1_onnode.map");

    const auto player_start_pos = qvec3d(-192, 132, 56);

    SCOPED_TRACE("hull0 is empty at the player start");
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], player_start_pos));

    SCOPED_TRACE("hull1/2 are empty just above the player start");
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[0], player_start_pos + qvec3d(0, 0, 1)));
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 2, &bsp.dmodels[0], player_start_pos + qvec3d(0, 0, 1)));

    SCOPED_TRACE("hull0/1/2 are solid in the void");
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], player_start_pos + qvec3d(0, 0, 1000)));
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[0], player_start_pos + qvec3d(0, 0, 1000)));
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 2, &bsp.dmodels[0], player_start_pos + qvec3d(0, 0, 1000)));
}

TEST(testmapsQ1, hullsFlag)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_hulls.map");

    ASSERT_EQ(3, bsp.dmodels.size()); // world and 2 func_wall's

    {
        const auto in_bmodel_pos = qvec3d(-152, -168, 168);

        // the func_wall has _hulls is set to 5 = 0b101, so generate hulls 0 and 2 (blocks shambler and line traces but
        // player can walk through)

        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[1], in_bmodel_pos));
        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[1], in_bmodel_pos));
        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 2, &bsp.dmodels[1], in_bmodel_pos));

        EXPECT_TRUE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[1], in_bmodel_pos + qvec3d(8, 0, 0)));
    }

    {
        // the second one has _hulls 6 = 0b110, so generate hulls 1 and 2 (blocks player + shambler, but no visual
        // faces and point-size hull traces can pass through)

        const auto in_bmodel_pos2 = qvec3d(-152, 24, 168);

        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[2], in_bmodel_pos2));
        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[2], in_bmodel_pos2));
        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 2, &bsp.dmodels[2], in_bmodel_pos2));

        EXPECT_FALSE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[2], in_bmodel_pos2 + qvec3d(8, 0, 0)));
    }
}

TEST(testmapsQ1, 0125UnitFaces)
{
    GTEST_SKIP();

    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_0125unit_faces.map");

    EXPECT_EQ(bsp.loadversion, &bspver_q1);
    EXPECT_EQ(2, bsp.dfaces.size());
}

TEST(testmapsQ1, mountain)
{
    GTEST_SKIP();

    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_mountain.map");

    EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);
    EXPECT_TRUE(prt);
    CheckFilled(bsp);
}

/**
 * Q1 sealing test:
 * - hull0 can use Q2 method (fill inside)
 * - hull1+ can't, because it would cause areas containing no entities but connected by a thin gap to the
 *   rest of the world to get sealed off as solid.
 **/
TEST(testmapsQ1, sealing)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_sealing.map");

    EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);

    const qvec3d in_start_room{-192, 144, 104};
    const qvec3d in_emptyroom{-168, 544, 104};
    const qvec3d in_void{-16, -800, 56};
    const qvec3d connected_by_thin_gap{72, 136, 104};

    // check leaf contents in hull 0
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], in_start_room)->contents);
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], in_emptyroom)
                                  ->contents); // can get sealed, since there are no entities
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], in_void)->contents);
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], connected_by_thin_gap)->contents);

    // check leaf contents in hull 1 (uses outside filling)
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[0], in_start_room));
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[0], in_emptyroom));
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[0], in_void));
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[0], connected_by_thin_gap));

    // check leaf contents in hull 2 (uses outside filling)
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 2, &bsp.dmodels[0], in_start_room));
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 2, &bsp.dmodels[0], in_emptyroom));
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 2, &bsp.dmodels[0], in_void));
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 2, &bsp.dmodels[0], connected_by_thin_gap));

    EXPECT_EQ(prt->portals.size(), 2);
    EXPECT_EQ(prt->portalleafs, 3); // 2 connected rooms + gap (other room is filled in with solid)
    EXPECT_EQ(prt->portalleafs_real, 3); // no detail, so same as above
}

TEST(testmapsQ1, csg)
{
    auto *game = bspver_q1.game;

    auto &entity = LoadMapPath("q1_csg.map");

    ASSERT_EQ(entity.mapbrushes.size(), 2);

    bspbrush_t::container bspbrushes;
    for (int i = 0; i < 2; ++i) {
        auto b =
            LoadBrush(entity, entity.mapbrushes[i], game->create_contents_from_native(CONTENTS_SOLID), 0, std::nullopt);

        EXPECT_EQ(6, b->sides.size());

        bspbrushes.push_back(bspbrush_t::make_ptr(std::move(*b)));
    }

    auto csged = CSGFaces(bspbrushes);
    EXPECT_EQ(2, csged.size());

    for (int i = 0; i < 2; ++i) {
        EXPECT_EQ(5, csged[i]->sides.size());
    }
}

/**
 * Test for WAD internal textures
 **/
TEST(testmapsQ1, wadInternal)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_simple.map");

    EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);

    EXPECT_EQ(bsp.dtex.textures.size(), 4);
    // skip is only here because of the water
    EXPECT_EQ(bsp.dtex.textures[0].name, "skip");

    EXPECT_EQ(bsp.dtex.textures[1].name, "orangestuff8");
    EXPECT_EQ(bsp.dtex.textures[2].name, "*zwater1");
    EXPECT_EQ(bsp.dtex.textures[3].name, "brown_brick");

    EXPECT_FALSE(bsp.dtex.textures[1].data.empty());
    EXPECT_FALSE(bsp.dtex.textures[2].data.empty());
    EXPECT_FALSE(bsp.dtex.textures[3].data.empty());

    EXPECT_TRUE(img::load_mip("orangestuff8", bsp.dtex.textures[1].data, false, bsp.loadversion->game));
    EXPECT_TRUE(img::load_mip("*zwater1", bsp.dtex.textures[2].data, false, bsp.loadversion->game));
    EXPECT_TRUE(img::load_mip("brown_brick", bsp.dtex.textures[3].data, false, bsp.loadversion->game));
}

/**
 * Test for WAD internal textures
 **/
TEST(testmapsQ1, wadExternal)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("qbsp_simple.map", {"-xwadpath", std::string(testmaps_dir)});

    EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);

    EXPECT_EQ(bsp.dtex.textures.size(), 4);
    // skip is only here because of the water
    EXPECT_EQ(bsp.dtex.textures[0].name, "skip");

    EXPECT_EQ(bsp.dtex.textures[1].name, "orangestuff8");
    EXPECT_EQ(bsp.dtex.textures[2].name, "*zwater1");
    EXPECT_EQ(bsp.dtex.textures[3].name, "brown_brick");

    EXPECT_EQ(bsp.dtex.textures[1].data.size(), sizeof(dmiptex_t));
    EXPECT_EQ(bsp.dtex.textures[2].data.size(), sizeof(dmiptex_t));
    EXPECT_EQ(bsp.dtex.textures[3].data.size(), sizeof(dmiptex_t));
}

TEST(testmapsQ1, looseTextures)
{
    SCOPED_TRACE("loose textures are only loaded when -notex is in use");

    auto q1_loose_textures_path = std::filesystem::path(testmaps_dir) / "q1_loose_textures";

    const auto [bsp, bspx, prt] =
        LoadTestmapQ1("q1_loose_textures.map", {"-path", q1_loose_textures_path.string(), "-notex"});

    EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);

    // FIXME: we shouldn't really write out skip
    const miptex_t &skip = bsp.dtex.textures[0];
    EXPECT_EQ(skip.name, "");
    EXPECT_TRUE(skip.null_texture);
    EXPECT_EQ(skip.width, 0);
    EXPECT_EQ(skip.height, 0);
    EXPECT_EQ(skip.data.size(), 0);

    const miptex_t &floor_purple_c = bsp.dtex.textures[1];
    EXPECT_EQ(floor_purple_c.name, "floor_purple_c");
    EXPECT_FALSE(floor_purple_c.null_texture);
    EXPECT_EQ(floor_purple_c.width, 64);
    EXPECT_EQ(floor_purple_c.height, 64);
    EXPECT_EQ(floor_purple_c.data.size(), sizeof(dmiptex_t));
    EXPECT_THAT(floor_purple_c.offsets, testing::ElementsAre(0, 0, 0, 0));

    const miptex_t &wall_tan_a = bsp.dtex.textures[2];
    EXPECT_EQ(wall_tan_a.name, "wall_tan_a");
    EXPECT_FALSE(wall_tan_a.null_texture);
    EXPECT_EQ(wall_tan_a.width, 64);
    EXPECT_EQ(wall_tan_a.height, 64);
    EXPECT_EQ(wall_tan_a.data.size(), sizeof(dmiptex_t));
    EXPECT_THAT(wall_tan_a.offsets, testing::ElementsAre(0, 0, 0, 0));
}

TEST(testmapsQ1, looseTexturesIgnored)
{
    SCOPED_TRACE("q1 should only load textures from .wad's. loose textures should not be included.");

    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_loose_textures_ignored/q1_loose_textures_ignored.map");

    EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);

    ASSERT_EQ(bsp.dtex.textures.size(), 4);

    // FIXME: we shouldn't really write out skip
    const miptex_t &skip = bsp.dtex.textures[0];
    EXPECT_EQ(skip.name, "skip");
    EXPECT_FALSE(skip.null_texture);
    EXPECT_EQ(skip.width, 64);
    EXPECT_EQ(skip.height, 64);
    EXPECT_GT(skip.data.size(), sizeof(dmiptex_t));

    // the .map directory contains a "orangestuff8.png" which is 16x16.
    // make sure it's not picked up (https://github.com/ericwa/ericw-tools/issues/404).
    const miptex_t &orangestuff8 = bsp.dtex.textures[1];
    EXPECT_EQ(orangestuff8.name, "orangestuff8");
    EXPECT_FALSE(orangestuff8.null_texture);
    EXPECT_EQ(orangestuff8.width, 64);
    EXPECT_EQ(orangestuff8.height, 64);
    EXPECT_GT(orangestuff8.data.size(), sizeof(dmiptex_t));

    const miptex_t &zwater1 = bsp.dtex.textures[2];
    EXPECT_EQ(zwater1.name, "*zwater1");
    EXPECT_FALSE(zwater1.null_texture);
    EXPECT_EQ(zwater1.width, 64);
    EXPECT_EQ(zwater1.height, 64);
    EXPECT_GT(zwater1.data.size(), sizeof(dmiptex_t));

    const miptex_t &brown_brick = bsp.dtex.textures[3];
    EXPECT_EQ(brown_brick.name, "brown_brick");
    EXPECT_FALSE(brown_brick.null_texture);
    EXPECT_EQ(brown_brick.width, 128);
    EXPECT_EQ(brown_brick.height, 128);
    EXPECT_GT(brown_brick.data.size(), sizeof(dmiptex_t));
}

/**
 * Test that we automatically try to load X.wad when compiling X.map
 **/
TEST(testmapsQ1, wadMapname)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_wad_mapname.map");

    EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);

    EXPECT_EQ(bsp.dtex.textures.size(), 2);
    EXPECT_EQ(bsp.dtex.textures[0].name, ""); // skip
    EXPECT_EQ(bsp.dtex.textures[0].data.size(), 0); // no texture data
    EXPECT_TRUE(bsp.dtex.textures[0].null_texture); // no texture data

    EXPECT_EQ(bsp.dtex.textures[1].name, "{trigger");
    EXPECT_GT(bsp.dtex.textures[1].data.size(), sizeof(dmiptex_t));
}

TEST(testmapsQ1, mergeMaps)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_merge_maps_base.map", {"-add", "q1_merge_maps_addition.map"});

    EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);

    // check brushwork from the two maps is merged
    ASSERT_TRUE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], {5, 0, 16}, {0, 0, 1}));
    ASSERT_TRUE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], {-5, 0, 16}, {0, 0, 1}));

    // check that the worldspawn keys from the base map are used
    auto ents = EntData_Parse(bsp);
    ASSERT_EQ(ents.size(), 3); // worldspawn, info_player_start, func_wall

    ASSERT_EQ(ents[0].get("classname"), "worldspawn");
    EXPECT_EQ(ents[0].get("message"), "merge maps base");

    // check info_player_start
    auto it = std::find_if(ents.begin(), ents.end(),
        [](const entdict_t &dict) -> bool { return dict.get("classname") == "info_player_start"; });
    ASSERT_NE(it, ents.end());

    // check func_wall entity from addition map is included
    it = std::find_if(
        ents.begin(), ents.end(), [](const entdict_t &dict) -> bool { return dict.get("classname") == "func_wall"; });
    ASSERT_NE(it, ents.end());
}

/**
 * Tests that hollow obj2map style geometry (tetrahedrons) get filled in, in all hulls.
 */
TEST(testmapsQ1, rocks)
{
    GTEST_SKIP();

    constexpr auto *q1_rocks_structural_cube = "q1_rocks_structural_cube.map";

    const auto mapnames = {
        "q1_rocks.map", // box room with a func_detail "mountain" of tetrahedrons with a hollow inside
        "q1_rocks_merged.map", // same as above but the mountain has been merged in the .map file into 1 brush
        "q1_rocks_structural.map", // same as q1_rocks.map but without the use of func_detail
        "q1_rocks_structural_merged.map",
        q1_rocks_structural_cube // simpler version where the mountain is just a cube
    };
    for (auto *mapname : mapnames) {
        SCOPED_TRACE(mapname);

        const auto [bsp, bspx, prt] = LoadTestmapQ1(mapname);

        EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);

        const qvec3d point{48, 320, 88};

        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], point));
        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[0], point));
        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 2, &bsp.dmodels[0], point));

        for (int i = 1; i <= 2; ++i) {
            SCOPED_TRACE(fmt::format("hull {}", i));

            const auto clipnodes = CountClipnodeLeafsByContentType(bsp, i);

            ASSERT_EQ(clipnodes.size(), 2);
            ASSERT_NE(clipnodes.find(CONTENTS_SOLID), clipnodes.end());
            ASSERT_NE(clipnodes.find(CONTENTS_EMPTY), clipnodes.end());

            // 6 for the walls of the box, and 1 for the rock structure, which is convex
            EXPECT_EQ(clipnodes.at(CONTENTS_SOLID), 7);

            if (std::string(q1_rocks_structural_cube) == mapname) {
                EXPECT_EQ((5 + 6), CountClipnodeNodes(bsp, i));
            }
        }

        // for completion's sake, check the nodes
        if (std::string(q1_rocks_structural_cube) == mapname) {
            EXPECT_EQ((5 + 6), bsp.dnodes.size());
        }
    }
}

static void CountClipnodeLeafsByContentType_r(const mbsp_t &bsp, int clipnode, std::map<int, int> &result)
{
    if (clipnode < 0) {
        // we're in a leaf node and `clipnode` is actually the content type
        ++result[clipnode];
        return;
    }

    auto &node = bsp.dclipnodes.at(clipnode);
    CountClipnodeLeafsByContentType_r(bsp, node.children[0], result);
    CountClipnodeLeafsByContentType_r(bsp, node.children[1], result);
}

std::map<int, int> CountClipnodeLeafsByContentType(const mbsp_t &bsp, int hullnum)
{
    Q_assert(hullnum > 0);

    int headnode = bsp.dmodels.at(0).headnode.at(hullnum);
    std::map<int, int> result;
    CountClipnodeLeafsByContentType_r(bsp, headnode, result);

    return result;
}

static int CountClipnodeNodes_r(const mbsp_t &bsp, int clipnode)
{
    if (clipnode < 0) {
        // we're in a leaf node and `clipnode` is actually the content type
        return 0;
    }

    auto &node = bsp.dclipnodes.at(clipnode);
    return 1 + CountClipnodeNodes_r(bsp, node.children[0]) + CountClipnodeNodes_r(bsp, node.children[1]);
}

/**
 * Count the non-leaf clipnodes of the worldmodel for the given hull's decision tree.
 */
int CountClipnodeNodes(const mbsp_t &bsp, int hullnum)
{
    Q_assert(hullnum > 0);

    int headnode = bsp.dmodels.at(0).headnode.at(hullnum);
    return CountClipnodeNodes_r(bsp, headnode);
}

TEST(testmapsQ1, hullExpansionBasic)
{
    // this has a func_wall with a triangular prism (5 sides):
    //
    //  ^
    //  |    ^-------\   this end is sheared upwards a bit
    // +Z   /_\_______\
    //  |
    //  ---- +Y -------->
    //
    // The way the BRUSHLIST bspx lump makes the AABB of the brush implicit
    // makes it hard to come up with examples for testing that the "cap" planes
    // are being inserted.
    //
    // this one is completely broken if you try to walk on the top edge of the prism,
    // and the cap planes are disabled (e.g. return at the start of AddBrushBevels)

    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_hull_expansion.map", {"-wrbrushes"});

    const bspxbrushes lump = deserialize<bspxbrushes>(bspx.at("BRUSHLIST"));
    ASSERT_EQ(lump.models.size(), 2); // world + 1x func_wall

    const auto &funcwall = lump.models.at(1);
    ASSERT_EQ(funcwall.brushes.size(), 1);

    const auto &prism = funcwall.brushes.at(0);
    ASSERT_GE(prism.faces.size(), 3); // 2 non-axial faces, the sloped sides, plus the cap

    const qplane3d prism_top_cap_plane =
        qplane3d::from_points({qvec3d(-49.25, -64, 29.5), qvec3d(-62.75, -64, 29.5), qvec3d(-56, 800, 83.5)});

    // conver to qplane3d's
    std::vector<qplane3d> prism_planes;
    for (auto &prism_face : prism.faces) {
        prism_planes.push_back(qplane3d(prism_face.normal, prism_face.dist));
    }

    // check for presence to top cap
    using namespace testing;
    EXPECT_THAT(prism_planes,
        Contains(Truly([=](const qplane3d &inp) -> bool { return qv::epsilonEqual(prism_top_cap_plane, inp); })));
}

/**
 * Tests a bad hull expansion
 */
TEST(testmapsQ1, hullExpansionLip)
{
    GTEST_SKIP();

    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_hull_expansion_lip.map");

    EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);

    const qvec3d point{174, 308, 42};
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[0], point));

    for (int i = 1; i <= 2; ++i) {
        SCOPED_TRACE(fmt::format("hull {}", i));

        const auto clipnodes = CountClipnodeLeafsByContentType(bsp, i);

        ASSERT_EQ(clipnodes.size(), 2);
        ASSERT_NE(clipnodes.find(CONTENTS_SOLID), clipnodes.end());
        ASSERT_NE(clipnodes.find(CONTENTS_EMPTY), clipnodes.end());

        // room shaped like:
        //
        // |\    /|
        // | \__/ |
        // |______|
        //
        // 6 solid leafs for the walls/floor, 3 for the empty regions inside
        EXPECT_EQ(clipnodes.at(CONTENTS_SOLID), 6);
        EXPECT_EQ(clipnodes.at(CONTENTS_EMPTY), 3);

        // 6 walls + 2 floors
        EXPECT_EQ(CountClipnodeNodes(bsp, i), 8);
    }
}

TEST(testmapsQ1, hull1ContentTypes)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_hull1_content_types.map");

    EXPECT_EQ(GAME_QUAKE, bsp.loadversion->game->id);

    enum leaf
    {
        shared_leaf_0,
        new_leaf
    };

    struct expected_types_t
    {
        int hull0_contenttype;
        leaf hull0_leaf;

        int hull1_contenttype;
    };

    const std::vector<std::tuple<qvec3d, expected_types_t>> expected{
        // box center,   hull0 contents,  hull0 leaf,    hull1 contents
        {{0, 0, 0}, {CONTENTS_SOLID, shared_leaf_0, CONTENTS_SOLID}},
        {{64, 0, 0}, {CONTENTS_WATER, new_leaf, CONTENTS_EMPTY}}, // liquids are absent in hull1
        {{128, 0, 0}, {CONTENTS_SLIME, new_leaf, CONTENTS_EMPTY}},
        {{192, 0, 0}, {CONTENTS_LAVA, new_leaf, CONTENTS_EMPTY}},
        {{256, 0, 0}, {CONTENTS_SKY, new_leaf, CONTENTS_SOLID}}, // sky is solid in hull1
        {{320, 0, 0}, {CONTENTS_SOLID, shared_leaf_0, CONTENTS_SOLID}}, // func_detail is solid in hull1
        {{384, 0, 0}, {CONTENTS_SOLID, new_leaf, CONTENTS_SOLID}}, // func_detail_fence is solid in hull1. uses a new
        // leaf in hull0 because it can be seen through
        {{384, -64, 0},
            {CONTENTS_SOLID, new_leaf, CONTENTS_SOLID}}, // func_detail_fence + _mirrorinside is solid in hull1
        {{448, 0, 0}, {CONTENTS_EMPTY, new_leaf, CONTENTS_EMPTY}}, // func_detail_illusionary is empty in hull1
        {{448, -64, 0},
            {CONTENTS_EMPTY, new_leaf, CONTENTS_EMPTY}}, // func_detail_illusionary + _mirrorinside is empty in hull1
        {{512, 0, 0}, {CONTENTS_SOLID, shared_leaf_0, CONTENTS_SOLID}}, // func_detail_wall is solid in hull1
        {{576, 0, 0}, {CONTENTS_EMPTY, new_leaf, CONTENTS_SOLID}}, // clip is empty in hull0, solid in hull1
    };

    for (const auto &[point, expected_types] : expected) {
        std::string message = qv::to_string(point);
        SCOPED_TRACE(message);

        // hull 0
        auto *hull0_leaf = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], point);

        EXPECT_EQ(expected_types.hull0_contenttype, hull0_leaf->contents);
        ptrdiff_t hull0_leaf_index = hull0_leaf - &bsp.dleafs[0];

        if (expected_types.hull0_leaf == shared_leaf_0) {
            EXPECT_EQ(hull0_leaf_index, 0);
        } else {
            EXPECT_NE(hull0_leaf_index, 0);
        }

        // hull 1
        EXPECT_EQ(expected_types.hull1_contenttype, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[0], point));
    }
}

TEST(qbsp, BrushFromBounds)
{
    map.reset();
    qbsp_options.reset();
    qbsp_options.worldextent.set_value(1024, settings::source::COMMANDLINE);

    auto brush = BrushFromBounds({{2, 2, 2}, {32, 32, 32}});

    EXPECT_EQ(brush->sides.size(), 6);

    const auto top_winding = winding_t{{2, 2, 32}, {2, 32, 32}, {32, 32, 32}, {32, 2, 32}};
    const auto bottom_winding = winding_t{{32, 2, 2}, {32, 32, 2}, {2, 32, 2}, {2, 2, 2}};

    int found = 0;

    for (auto &side : brush->sides) {
        EXPECT_TRUE(side.w);

        if (side.w.directional_equal(top_winding)) {
            found++;
            auto &plane = side.get_plane();
            EXPECT_EQ(plane.get_normal(), qvec3d(0, 0, 1));
            EXPECT_EQ(plane.get_dist(), 32);
        }

        if (side.w.directional_equal(bottom_winding)) {
            found++;
            auto plane = side.get_plane();
            EXPECT_EQ(plane.get_normal(), qvec3d(0, 0, -1));
            EXPECT_EQ(plane.get_dist(), -2);
        }
    }
    EXPECT_EQ(found, 2);
}

TEST(qbspQ1, waterSubdivisionWithLitWaterOff)
{
    SCOPED_TRACE("-litwater 0 should suppress water subdivision");

    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_water_subdivision.map", {"-litwater", "0"});

    auto faces = FacesWithTextureName(bsp, "*swater5");
    EXPECT_EQ(2, faces.size());

    for (auto *face : faces) {
        auto *texinfo = BSP_GetTexinfo(&bsp, face->texinfo);
        EXPECT_EQ(texinfo->flags.native_q1, TEX_SPECIAL);
    }
}

TEST(qbspQ1, waterSubdivisionWithDefaults)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_water_subdivision.map");

    auto faces = FacesWithTextureName(bsp, "*swater5");
    EXPECT_GT(faces.size(), 2);

    for (auto *face : faces) {
        auto *texinfo = BSP_GetTexinfo(&bsp, face->texinfo);
        EXPECT_EQ(texinfo->flags.native_q1, 0);
    }
}

TEST(qbspQ1, waterSubdivisionWithNosubdivide)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_water_subdivision.map", {"-nosubdivide"});

    auto faces = FacesWithTextureName(bsp, "*swater5");
    EXPECT_EQ(faces.size(), 2); // top and bottom

    for (auto *face : faces) {
        auto *texinfo = BSP_GetTexinfo(&bsp, face->texinfo);
        EXPECT_EQ(texinfo->flags.native_q1, 0); // i.e., lightmapped (not TEX_SPECIAL)
    }
}

TEST(qbspQ1, texturesSearchRelativeToCurrentDirectory)
{
    // QuArK runs the compilers like this:
    //
    // working directory: "c:\quake\tmpquark"
    // command line:      "maps\something.map"
    // worldspawn key:    "wad" "gfx/quark.wad"
    // wad located in:    "c:\quake\tmpquark\gfx\quark.wad"

    auto target_gfx_dir = fs::current_path() / "gfx";

    fs::create_directory(target_gfx_dir);

    try {
        fs::copy(std::filesystem::path(testmaps_dir) / "deprecated" / "free_wad.wad", target_gfx_dir);
    } catch (const fs::filesystem_error &e) {
        logging::print("{}\n", e.what());
    }

    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_cwd_relative_wad.map");
    ASSERT_EQ(2, bsp.dtex.textures.size());
    // FIXME: we shouldn't really be writing skip
    EXPECT_EQ("", bsp.dtex.textures[0].name);

    // make sure the texture was written
    EXPECT_EQ("orangestuff8", bsp.dtex.textures[1].name);
    EXPECT_EQ(64, bsp.dtex.textures[1].width);
    EXPECT_EQ(64, bsp.dtex.textures[1].height);
    EXPECT_GT(bsp.dtex.textures[1].data.size(), 0);
}

// specifically designed to break the old isHexen2()
// (has 0 faces, and model lump size is divisible by both Q1 and H2 model struct size)
TEST(qbspQ1, skipOnly)
{
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_skip_only.map");

    EXPECT_EQ(bsp.loadversion, &bspver_q1);
    EXPECT_EQ(0, bsp.dfaces.size());
}

// specifically designed to break the old isHexen2()
// (has 0 faces, and model lump size is divisible by both Q1 and H2 model struct size)
TEST(qbspH2, skipOnly)
{
    const auto [bsp, bspx, prt] = LoadTestmap("h2_skip_only.map", {"-hexen2"});

    EXPECT_EQ(bsp.loadversion, &bspver_h2);
    EXPECT_EQ(0, bsp.dfaces.size());
}

TEST(qbspQ1, hull1Fail)
{
    GTEST_SKIP();

    SCOPED_TRACE("weird example of a phantom clip brush in hull1");
    const auto [bsp, bspx, prt] = LoadTestmap("q1_hull1_fail.map");

    {
        SCOPED_TRACE("contents at info_player_start");
        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[0], qvec3d{-2256, -64, 264}));
    }
    {
        SCOPED_TRACE("contents at air_bubbles");
        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[0], qvec3d{-2164, 126, 260}));
    }
    {
        SCOPED_TRACE("contents in void");
        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], qvec3d{0, 0, 0}));
        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[0], qvec3d{0, 0, 0}));
    }
}

TEST(qbspQ1, skyWindow)
{
    SCOPED_TRACE("faces partially covered by sky were getting wrongly merged and deleted");
    const auto [bsp, bspx, prt] = LoadTestmap("q1_sky_window.map");

    {
        SCOPED_TRACE("faces around window");
        EXPECT_TRUE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], qvec3d(-184, -252, -32))); // bottom
        EXPECT_TRUE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], qvec3d(-184, -252, 160))); // top
        EXPECT_TRUE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], qvec3d(-184, -288, 60))); // left
        EXPECT_TRUE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], qvec3d(-184, -224, 60))); // right
    }
}

TEST(qbspQ1, liquidSoftware)
{
    SCOPED_TRACE("map with just 1 liquid brush + a 'skip' platform, has render corruption on tyrquake");
    const auto [bsp, bspx, prt] = LoadTestmap("q1_liquid_software.map");

    const qvec3d top_face_point{-56, -56, 8};
    const qvec3d side_face_point{-56, -72, -8};

    auto *top = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], top_face_point, {0, 0, 1});
    auto *top_inwater = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], top_face_point, {0, 0, -1});

    auto *side = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], side_face_point, {0, -1, 0});
    auto *side_inwater = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], side_face_point, {0, 1, 0});

    ASSERT_TRUE(top);
    ASSERT_TRUE(top_inwater);
    ASSERT_TRUE(side);
    ASSERT_TRUE(side_inwater);

    // gather edge set used in and out of water.
    // recall that if edge 5 is from vert 12 to vert 13,
    // edge -5 is from vert 13 to vert 12.

    // for this test, we are converting directed to undirected
    // because we want to make sure there's no reuse across in-water and
    // out-of-water, which breaks software renderers.
    std::set<int> outwater_undirected_edges;
    std::set<int> inwater_undirected_edges;

    auto add_face_edges_to_set = [](const mbsp_t &b, const mface_t &face, std::set<int> &set) {
        for (int i = face.firstedge; i < (face.firstedge + face.numedges); ++i) {
            int edge = b.dsurfedges.at(i);

            // convert directed to undirected
            if (edge < 0) {
                edge = -edge;
            }

            set.insert(edge);
        }
    };

    add_face_edges_to_set(bsp, *top, outwater_undirected_edges);
    add_face_edges_to_set(bsp, *side, outwater_undirected_edges);

    add_face_edges_to_set(bsp, *top_inwater, inwater_undirected_edges);
    add_face_edges_to_set(bsp, *side_inwater, inwater_undirected_edges);

    EXPECT_EQ(7, outwater_undirected_edges.size());
    EXPECT_EQ(7, inwater_undirected_edges.size());

    // make sure there's no reuse between out-of-water and in-water
    for (int e : outwater_undirected_edges) {
        EXPECT_EQ(inwater_undirected_edges.find(e), inwater_undirected_edges.end());
    }
}

TEST(qbspQ1, edgeSharingSoftware)
{
    SCOPED_TRACE(
        "the software renderer only allows a given edge to be reused at most once, as the backwards version (negative index)");
    const auto [bsp, bspx, prt] = LoadTestmap("q1_edge_sharing_software.map");

    std::map<int, std::vector<const mface_t *>> signed_edge_faces;
    for (auto &face : bsp.dfaces) {
        for (int i = face.firstedge; i < (face.firstedge + face.numedges); ++i) {
            // may be negative
            const int edge = bsp.dsurfedges.at(i);

            signed_edge_faces[edge].push_back(&face);
        }
    }

    for (auto &[edge, faces] : signed_edge_faces) {
        EXPECT_EQ(1, faces.size());
    }
}

TEST(qbspQ1, missingTexture)
{
    const auto [bsp, bspx, prt] = LoadTestmap("q1_missing_texture.map");

    ASSERT_EQ(2, bsp.dtex.textures.size());

    // FIXME: we shouldn't really be writing skip
    // (our test data includes an actual "skip" texture,
    // so that gets included in the bsp.)
    EXPECT_EQ("skip", bsp.dtex.textures[0].name);
    EXPECT_FALSE(bsp.dtex.textures[0].null_texture);
    EXPECT_EQ(64, bsp.dtex.textures[0].width);
    EXPECT_EQ(64, bsp.dtex.textures[0].height);

    EXPECT_EQ("", bsp.dtex.textures[1].name);
    EXPECT_TRUE(bsp.dtex.textures[1].null_texture);

    EXPECT_EQ(6, bsp.dfaces.size());
}

TEST(qbspQ1, missingTextureAndMissingTexturesAsZeroSize)
{
    const auto [bsp, bspx, prt] = LoadTestmap("q1_missing_texture.map", {"-missing_textures_as_zero_size"});

    ASSERT_EQ(2, bsp.dtex.textures.size());

    // FIXME: we shouldn't really be writing skip
    // (our test data includes an actual "skip" texture,
    // so that gets included in the bsp.)
    EXPECT_EQ("skip", bsp.dtex.textures[0].name);
    EXPECT_FALSE(bsp.dtex.textures[0].null_texture);
    EXPECT_EQ(64, bsp.dtex.textures[0].width);
    EXPECT_EQ(64, bsp.dtex.textures[0].height);

    EXPECT_EQ("somemissingtext", bsp.dtex.textures[1].name);
    EXPECT_FALSE(bsp.dtex.textures[1].null_texture);
    EXPECT_EQ(0, bsp.dtex.textures[1].width);
    EXPECT_EQ(0, bsp.dtex.textures[1].height);

    EXPECT_EQ(6, bsp.dfaces.size());
}

TEST(qbspQ1, notex)
{
    const auto [bsp, bspx, prt] = LoadTestmap("q1_cube.map", {"-notex"});

    ASSERT_EQ(2, bsp.dtex.textures.size());

    {
        // FIXME: we shouldn't really be writing skip
        // (our test data includes an actual "skip" texture,
        // so that gets included in the bsp.)
        auto &t0 = bsp.dtex.textures[0];
        EXPECT_EQ("skip", t0.name);
        EXPECT_FALSE(t0.null_texture);
        EXPECT_EQ(64, t0.width);
        EXPECT_EQ(64, t0.height);
        EXPECT_EQ(t0.data.size(), sizeof(dmiptex_t));
        for (int i = 0; i < 4; ++i)
            EXPECT_EQ(t0.offsets[i], 0);
    }

    {
        auto &t1 = bsp.dtex.textures[1];
        EXPECT_EQ("orangestuff8", t1.name);
        EXPECT_FALSE(t1.null_texture);
        EXPECT_EQ(64, t1.width);
        EXPECT_EQ(64, t1.height);
        EXPECT_EQ(t1.data.size(), sizeof(dmiptex_t));
        for (int i = 0; i < 4; ++i)
            EXPECT_EQ(t1.offsets[i], 0);
    }
}

TEST(qbspHL, basic)
{
    const auto [bsp, bspx, prt] = LoadTestmap("hl_basic.map", {"-hlbsp"});
    EXPECT_TRUE(prt);

    ASSERT_EQ(2, bsp.dtex.textures.size());

    // FIXME: we shouldn't really be writing skip
    EXPECT_TRUE(bsp.dtex.textures[0].null_texture);

    EXPECT_EQ("hltest", bsp.dtex.textures[1].name);
    EXPECT_FALSE(bsp.dtex.textures[1].null_texture);
    EXPECT_EQ(64, bsp.dtex.textures[1].width);
    EXPECT_EQ(64, bsp.dtex.textures[1].height);
}

TEST(qbspHL, liquids)
{
    const auto [bsp, bspx, prt] = LoadTestmap("hl_liquids.map", {"-hlbsp", "-notex"});
    EXPECT_TRUE(prt);

    const qvec3f liquid_top_face_pos{104, -424, 64};
    const qvec3f liquid_interior_pos{104, -424, 40};

    const auto *top_face = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], liquid_top_face_pos, {0, 0, 1});
    ASSERT_TRUE(top_face);

    EXPECT_EQ(Face_TextureNameView(&bsp, top_face), "!liquidtest");

    EXPECT_EQ(CONTENTS_WATER, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], liquid_interior_pos));
}

TEST(qbspHL, currents)
{
    const auto [bsp, bspx, prt] = LoadTestmap("hl_currents.map", {"-hlbsp"});
    EXPECT_TRUE(prt);

    // check the contents at a few points
    EXPECT_EQ(HL_CONTENTS_CURRENT_90, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], {200, -200, -8}));
    EXPECT_EQ(HL_CONTENTS_CURRENT_0, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], {376, -56, -8}));

    // we're not generating faces between different currents, unlike the vanilla compiler
    // (we could, but it'd be more work)
    const auto *cur90_cur0_transition = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], {208, -64, -8});
    ASSERT_FALSE(cur90_cur0_transition);
}

TEST(qbspQ1, wrbrushesAndMiscExternalMap)
{
    const auto [bsp, bspx, prt] = LoadTestmap("q1_external_map_base.map", {"-wrbrushes"});

    bspxbrushes lump = deserialize<bspxbrushes>(bspx.at("BRUSHLIST"));

    ASSERT_EQ(lump.models.size(), 1);

    auto &model = lump.models.at(0);
    ASSERT_EQ(model.brushes.size(), 1);

    auto &brush = model.brushes.at(0);
    ASSERT_EQ(brush.bounds.maxs(), qvec3f(64, 64, 16));
    ASSERT_EQ(brush.bounds.mins(), qvec3f(-64, -64, -16));
}

TEST(qbspQ1, wrbrushesContentTypes)
{
    const auto [bsp, bspx, prt] = LoadTestmap("q1_hull1_content_types.map", {"-wrbrushes"});

    const bspxbrushes lump = deserialize<bspxbrushes>(bspx.at("BRUSHLIST"));
    ASSERT_EQ(lump.models.size(), 7); // world + 6x func_wall (solid, water, slime, lava, sky, clip)

    auto &worldmodel = lump.models.at(0);
    ASSERT_EQ(worldmodel.numfaces, 0); // all faces are axial
    ASSERT_EQ(worldmodel.modelnum, 0);

    // clang-format off
    const std::vector<int> expected
    {
        CONTENTS_SOLID,
        CONTENTS_SOLID,
        CONTENTS_SOLID,
        CONTENTS_SOLID,
        CONTENTS_SOLID,
        CONTENTS_SOLID,
        CONTENTS_WATER,
        CONTENTS_SLIME,
        CONTENTS_LAVA,
        CONTENTS_SOLID,
        CONTENTS_SKY,
        BSPXBRUSHES_CONTENTS_CLIP,
        CONTENTS_SOLID, // detail solid in source map
        CONTENTS_SOLID, // detail fence in source map
        // detail illusionary brush should be omitted
        CONTENTS_SOLID, // detail fence in source map
        // detail illusionary brush should be omitted
        CONTENTS_SOLID // detail wall in source map
    };
    // clang-format on
    ASSERT_EQ(worldmodel.brushes.size(), expected.size());

    for (size_t i = 0; i < expected.size(); ++i) {
        SCOPED_TRACE(fmt::format("brush {}", i));
        EXPECT_EQ(expected[i], worldmodel.brushes[i].contents);
    }

    {
        SCOPED_TRACE("bmodel contents");

        // 6x func_wall

        // clang-format off
        const std::vector<int> expected_bmodel_contents
        {
            CONTENTS_SOLID, // was solid
            CONTENTS_SOLID, // was water
            CONTENTS_SOLID, // was slime
            CONTENTS_SOLID, // was lava
            CONTENTS_SOLID, // was sky

            // clip is the only contents that doesn't behave as a solid when used in bmodels: you can shoot through
            // it but not walk through it. By mapping to BSPXBRUSHES_CONTENTS_CLIP
            // we get the same behaviour in FTEQW with -wrbrushes, as we do in the q1bsp loaded in QS.
            BSPXBRUSHES_CONTENTS_CLIP, // was clip
        };
        // clang-format on

        for (int i = 1; i < 7; ++i) {
            int expected_content = expected_bmodel_contents.at(i - 1);
            auto &bmodel = lump.models.at(i);

            ASSERT_EQ(bmodel.numfaces, 0); // all faces are axial
            ASSERT_EQ(bmodel.modelnum, i);

            ASSERT_EQ(bmodel.brushes.size(), 1);
            EXPECT_EQ(bmodel.brushes[0].contents, expected_content);
        }
    }
}

TEST(qbsp, readBspxBrushes)
{
    auto bsp_path = std::filesystem::path(testmaps_dir) / "compiled" / "q1_cube.bsp";

    bspdata_t bspdata;
    LoadBSPFile(bsp_path, &bspdata);
    bspdata.version->game->init_filesystem(bsp_path, qbsp_options);
    ConvertBSPFormat(&bspdata, &bspver_generic);

    const bspxbrushes lump = deserialize<bspxbrushes>(bspdata.bspx.entries.at("BRUSHLIST"));
    ASSERT_EQ(lump.models.size(), 1);

    EXPECT_EQ(lump.models[0].modelnum, 0);
    EXPECT_EQ(lump.models[0].numfaces, 0);
    EXPECT_EQ(lump.models[0].ver, 1);
    ASSERT_EQ(lump.models[0].brushes.size(), 1);

    auto &brush = lump.models[0].brushes[0];
    EXPECT_EQ(brush.bounds, aabb3f(qvec3f{32, -240, 80}, qvec3f{80, -144, 112}));
    EXPECT_EQ(brush.contents, CONTENTS_SOLID);
    EXPECT_EQ(brush.faces.size(), 0);
}

TEST(qbspQ1, lqE3m4map)
{
    GTEST_SKIP();

    const auto [bsp, bspx, prt] = LoadTestmap("LibreQuake/lq1/maps/src/e3/e3m4.map");
    EXPECT_TRUE(prt);
}

TEST(qbspQ1, tjuncMatrix)
{
    // TODO: test opaque water in q1 mode
    const auto [b, bspx, prt] = LoadTestmap("q1_tjunc_matrix.map");
    const mbsp_t &bsp = b; // workaround clang not allowing capturing bindings in lambdas
    auto *game = bsp.loadversion->game;

    EXPECT_EQ(GAME_QUAKE, game->id);

    const qvec3d face_midpoint_origin{-24, 0, 24};
    const qvec3d face_midpoint_to_tjunc{8, 0, 8};
    const qvec3d z_delta_to_next_face{0, 0, 64};
    const qvec3d x_delta_to_next_face{-64, 0, 0};

    enum index_t : int
    {
        INDEX_SOLID = 0,
        INDEX_SOLID_DETAIL,
        INDEX_DETAIL_WALL,
        INDEX_DETAIL_FENCE,
        INDEX_DETAIL_FENCE_MIRRORINSIDE,
        INDEX_DETAIL_ILLUSIONARY,
        INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES,
        INDEX_WATER,
        INDEX_SKY
    };

    auto has_tjunc = [&](index_t horizontal, index_t vertical) -> bool {
        const qvec3d face_midpoint = face_midpoint_origin + (x_delta_to_next_face * static_cast<int>(horizontal)) +
                                     (z_delta_to_next_face * static_cast<int>(vertical));

        auto *f = BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], face_midpoint);

        const qvec3f tjunc_location = qvec3f(face_midpoint + face_midpoint_to_tjunc);

        for (int i = 0; i < f->numedges; ++i) {
            if (Face_PointAtIndex(&bsp, f, i) == tjunc_location) {
                return true;
            }
        }
        return false;
    };

    {
        SCOPED_TRACE("INDEX_SOLID horizontal - welds with anything opaque except detail_wall");
        EXPECT_TRUE(has_tjunc(INDEX_SOLID, INDEX_SOLID));
        EXPECT_TRUE(has_tjunc(INDEX_SOLID, INDEX_SOLID_DETAIL));
        EXPECT_FALSE(has_tjunc(INDEX_SOLID, INDEX_DETAIL_WALL));
        EXPECT_FALSE(has_tjunc(INDEX_SOLID, INDEX_DETAIL_FENCE));
        EXPECT_FALSE(has_tjunc(INDEX_SOLID, INDEX_DETAIL_FENCE_MIRRORINSIDE));
        EXPECT_FALSE(has_tjunc(INDEX_SOLID, INDEX_DETAIL_ILLUSIONARY));
        EXPECT_FALSE(has_tjunc(INDEX_SOLID, INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES));
        EXPECT_TRUE(has_tjunc(INDEX_SOLID, INDEX_WATER));
        EXPECT_TRUE(has_tjunc(INDEX_SOLID, INDEX_SKY));
    }

    {
        SCOPED_TRACE("INDEX_SOLID_DETAIL horizontal - welds with anything opaque except detail_wall");
        EXPECT_TRUE(has_tjunc(INDEX_SOLID_DETAIL, INDEX_SOLID));
        EXPECT_TRUE(has_tjunc(INDEX_SOLID_DETAIL, INDEX_SOLID_DETAIL));
        EXPECT_FALSE(has_tjunc(INDEX_SOLID_DETAIL, INDEX_DETAIL_WALL));
        EXPECT_FALSE(has_tjunc(INDEX_SOLID_DETAIL, INDEX_DETAIL_FENCE));
        EXPECT_FALSE(has_tjunc(INDEX_SOLID_DETAIL, INDEX_DETAIL_FENCE_MIRRORINSIDE));
        EXPECT_FALSE(has_tjunc(INDEX_SOLID_DETAIL, INDEX_DETAIL_ILLUSIONARY));
        EXPECT_FALSE(has_tjunc(INDEX_SOLID_DETAIL, INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES));
        // see INDEX_SOLID, INDEX_WATER explanation
        EXPECT_TRUE(has_tjunc(INDEX_SOLID_DETAIL, INDEX_WATER));
        EXPECT_TRUE(has_tjunc(INDEX_SOLID_DETAIL, INDEX_SKY));
    }

    {
        SCOPED_TRACE("INDEX_DETAIL_WALL horizontal");
        // solid cuts a hole in detail_wall
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_WALL, INDEX_SOLID));
        // solid detail cuts a hole in detail_wall
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_WALL, INDEX_SOLID_DETAIL));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_WALL, INDEX_DETAIL_WALL));
        EXPECT_FALSE(has_tjunc(INDEX_DETAIL_WALL, INDEX_DETAIL_FENCE));
        EXPECT_FALSE(has_tjunc(INDEX_DETAIL_WALL, INDEX_DETAIL_FENCE_MIRRORINSIDE));
        EXPECT_FALSE(has_tjunc(INDEX_DETAIL_WALL, INDEX_DETAIL_ILLUSIONARY));
        EXPECT_FALSE(has_tjunc(INDEX_DETAIL_WALL, INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES));
        // see INDEX_SOLID, INDEX_WATER explanation
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_WALL, INDEX_WATER));
        // sky cuts a hole in detail_wall
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_WALL, INDEX_SKY));
    }

    {
        SCOPED_TRACE("INDEX_DETAIL_FENCE horizontal");
        // solid cuts a hole in fence
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE, INDEX_SOLID));
        // solid detail cuts a hole in fence
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE, INDEX_SOLID_DETAIL));
        // detail wall cuts a hole in fence
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE, INDEX_DETAIL_WALL));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE, INDEX_DETAIL_FENCE));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE, INDEX_DETAIL_FENCE_MIRRORINSIDE));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE, INDEX_DETAIL_ILLUSIONARY));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE, INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES));
        // weld because both are translucent
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE, INDEX_WATER));
        // sky cuts a hole in fence
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE, INDEX_SKY));
    }

    {
        SCOPED_TRACE("INDEX_DETAIL_FENCE_MIRRORINSIDE horizontal");
        // solid cuts a hole in fence
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE_MIRRORINSIDE, INDEX_SOLID));
        // solid detail cuts a hole in fence
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE_MIRRORINSIDE, INDEX_SOLID_DETAIL));
        // detail wall cuts a hole in fence
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE_MIRRORINSIDE, INDEX_DETAIL_WALL));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE_MIRRORINSIDE, INDEX_DETAIL_FENCE));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE_MIRRORINSIDE, INDEX_DETAIL_FENCE_MIRRORINSIDE));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE_MIRRORINSIDE, INDEX_DETAIL_ILLUSIONARY));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE_MIRRORINSIDE, INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES));
        // weld because both are translucent
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE_MIRRORINSIDE, INDEX_WATER));
        // sky cuts a hole in fence
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_FENCE_MIRRORINSIDE, INDEX_SKY));
    }

    {
        SCOPED_TRACE("INDEX_DETAIL_ILLUSIONARY horizontal");
        // solid cuts a hole in illusionary
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY, INDEX_SOLID));
        // solid detail cuts a hole in illusionary
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY, INDEX_SOLID_DETAIL));
        // detail wall cuts a hole in illusionary
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY, INDEX_DETAIL_WALL));
        // fence and illusionary are both translucent, so weld
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY, INDEX_DETAIL_FENCE));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY, INDEX_DETAIL_FENCE_MIRRORINSIDE));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY, INDEX_DETAIL_ILLUSIONARY));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY, INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES));
        // weld because both are translucent
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY, INDEX_WATER));
        // sky cuts a hole in illusionary
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY, INDEX_SKY));
    }

    {
        SCOPED_TRACE("INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES horizontal");
        // solid cuts a hole in illusionary
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES, INDEX_SOLID));
        // solid detail cuts a hole in illusionary
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES, INDEX_SOLID_DETAIL));
        // detail wall cuts a hole in illusionary
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES, INDEX_DETAIL_WALL));
        // fence and illusionary are both translucent, so weld
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES, INDEX_DETAIL_FENCE));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES, INDEX_DETAIL_FENCE_MIRRORINSIDE));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES, INDEX_DETAIL_ILLUSIONARY));
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES, INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES));
        // weld because both are translucent
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES, INDEX_WATER));
        // sky cuts a hole in illusionary
        EXPECT_TRUE(has_tjunc(INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES, INDEX_SKY));
    }

    {
        SCOPED_TRACE("INDEX_WATER horizontal");
        // solid cuts a hole in water
        EXPECT_TRUE(has_tjunc(INDEX_WATER, INDEX_SOLID));
        // solid detail cuts a hole in illusionary
        EXPECT_TRUE(has_tjunc(INDEX_WATER, INDEX_SOLID_DETAIL));
        // detail wall cuts a hole in water
        EXPECT_TRUE(has_tjunc(INDEX_WATER, INDEX_DETAIL_WALL));
        EXPECT_TRUE(has_tjunc(INDEX_WATER, INDEX_DETAIL_FENCE));
        EXPECT_TRUE(has_tjunc(INDEX_WATER, INDEX_DETAIL_FENCE_MIRRORINSIDE));
        EXPECT_TRUE(has_tjunc(INDEX_WATER, INDEX_DETAIL_ILLUSIONARY));
        EXPECT_TRUE(has_tjunc(INDEX_WATER, INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES));
        EXPECT_TRUE(has_tjunc(INDEX_WATER, INDEX_WATER));
        EXPECT_TRUE(has_tjunc(INDEX_WATER, INDEX_SKY));
    }

    {
        SCOPED_TRACE("INDEX_SKY horizontal");
        EXPECT_TRUE(has_tjunc(INDEX_SKY, INDEX_SOLID));
        EXPECT_TRUE(has_tjunc(INDEX_SKY, INDEX_SOLID_DETAIL));
        EXPECT_FALSE(has_tjunc(INDEX_SKY, INDEX_DETAIL_WALL));
        EXPECT_FALSE(has_tjunc(INDEX_SKY, INDEX_DETAIL_FENCE));
        EXPECT_FALSE(has_tjunc(INDEX_SKY, INDEX_DETAIL_FENCE_MIRRORINSIDE));
        EXPECT_FALSE(has_tjunc(INDEX_SKY, INDEX_DETAIL_ILLUSIONARY));
        EXPECT_FALSE(has_tjunc(INDEX_SKY, INDEX_DETAIL_ILLUSIONARY_NOCLIPFACES));
        EXPECT_TRUE(has_tjunc(INDEX_SKY, INDEX_WATER));
        EXPECT_TRUE(has_tjunc(INDEX_SKY, INDEX_SKY));
    }
}

TEST(testmapsQ1, liquidIsDetail)
{
    // this is the portal between the underwater corridor and the main room
    const auto portal_underwater =
        prtfile_winding_t{{-168, -384, 32}, {-168, -320, 32}, {-168, -320, -32}, {-168, -384, -32}};
    EXPECT_EQ(qvec3d(1, 0, 0), portal_underwater.plane().normal); // normal is facing into the room

    // portal betweenn the upper corridor and the main room
    const auto portal_above = portal_underwater.translate({0, 320, 128});
    EXPECT_EQ(qvec3d(1, 0, 0), portal_above.plane().normal); // normal is facing into the room

    const qvec3d above_water_pos{40, -232, 104};
    const qvec3d below_water_pos{40, -232, -24};
    const qvec3d lower_corridor_pos{-216, -360, 8};
    const qvec3d upper_corridor_pos{-232, -40, 136};
    const qvec3d solid_pos{1024, 1024, 1024};

    {
        SCOPED_TRACE("transparent water");

        // by default, we're compiling with transparent water
        // this implies water is detail

        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_liquid_is_detail.map");
        ASSERT_TRUE(prt.has_value());

        // look up some leafs
        const mleaf_t *solid = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], solid_pos);
        const mleaf_t *above_water = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], above_water_pos);
        const mleaf_t *below_water = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], below_water_pos);
        const mleaf_t *lower_corridor = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], lower_corridor_pos);
        const mleaf_t *upper_corridor = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], upper_corridor_pos);

        // check solid leaf
        ASSERT_EQ(solid->visofs, 0); // this is meant to be ignored
        ASSERT_EQ(solid->contents, CONTENTS_SOLID);

        // check leafs count
        ASSERT_EQ(bsp.dleafs.size(), 5);

        // look up cluster nums from dleafinfos array
        ASSERT_EQ(prt->dleafinfos.size(), 5);
        int cluster_solid = prt->dleafinfos.at(BSP_GetLeafNum(&bsp, solid)).cluster;
        int cluster_above_water = prt->dleafinfos.at(BSP_GetLeafNum(&bsp, above_water)).cluster;
        int cluster_below_water = prt->dleafinfos.at(BSP_GetLeafNum(&bsp, below_water)).cluster;
        int cluster_lower_corridor = prt->dleafinfos.at(BSP_GetLeafNum(&bsp, lower_corridor)).cluster;
        int cluster_upper_corridor = prt->dleafinfos.at(BSP_GetLeafNum(&bsp, upper_corridor)).cluster;

        // check cluster values
        EXPECT_EQ(cluster_solid, 0); // this is meant to be ignored

        std::set<int> cluster_set{
            cluster_above_water, cluster_below_water, cluster_lower_corridor, cluster_upper_corridor};
        ASSERT_EQ(cluster_set, (std::set<int>{0, 1, 2}));
        ASSERT_EQ(cluster_above_water, cluster_below_water); // importantly, this shows the water is detail

        // only 3 clusters: room with water, side corridors
        EXPECT_EQ(prt->portalleafs, 3);
        EXPECT_EQ(prt->portalleafs_real, 4); // above water, in water, plus 2 side rooms.

        // check portal front / back clusters
        ASSERT_EQ(2, prt->portals.size());
        auto underwater_it = std::ranges::find_if(prt->portals, [&](const prtfile_portal_t &portal) -> bool {
            return portal.winding.directional_equal(portal_underwater);
        });
        auto above_it = std::ranges::find_if(prt->portals,
            [&](const prtfile_portal_t &portal) -> bool { return portal.winding.directional_equal(portal_above); });

        ASSERT_NE(underwater_it, prt->portals.end());
        ASSERT_NE(above_it, prt->portals.end());

        EXPECT_EQ(underwater_it->leafnums, (twosided<int>{cluster_below_water, cluster_lower_corridor}));
        EXPECT_EQ(above_it->leafnums, (twosided<int>{cluster_above_water, cluster_upper_corridor}));
    }

    {
        SCOPED_TRACE("opaque water");

        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_liquid_is_detail.map", {"-notranswater"});
        ASSERT_TRUE(prt.has_value());

        // look up some leafs
        const mleaf_t *solid = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], solid_pos);
        const mleaf_t *above_water = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], above_water_pos);
        const mleaf_t *below_water = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], below_water_pos);
        const mleaf_t *lower_corridor = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], lower_corridor_pos);
        const mleaf_t *upper_corridor = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], upper_corridor_pos);

        // check solid leaf
        ASSERT_EQ(solid->visofs, 0); // this is meant to be ignored
        ASSERT_EQ(solid->contents, CONTENTS_SOLID);

        // check leafs count
        ASSERT_EQ(bsp.dleafs.size(), 5);

        // look up cluster nums from dleafinfos array
        ASSERT_EQ(prt->dleafinfos.size(), 5);
        int cluster_solid = prt->dleafinfos.at(BSP_GetLeafNum(&bsp, solid)).cluster;
        int cluster_above_water = prt->dleafinfos.at(BSP_GetLeafNum(&bsp, above_water)).cluster;
        int cluster_below_water = prt->dleafinfos.at(BSP_GetLeafNum(&bsp, below_water)).cluster;
        int cluster_lower_corridor = prt->dleafinfos.at(BSP_GetLeafNum(&bsp, lower_corridor)).cluster;
        int cluster_upper_corridor = prt->dleafinfos.at(BSP_GetLeafNum(&bsp, upper_corridor)).cluster;

        // check cluster values
        EXPECT_EQ(cluster_solid, 0); // this is meant to be ignored
        std::set<int> cluster_set{
            cluster_above_water, cluster_below_water, cluster_lower_corridor, cluster_upper_corridor};
        ASSERT_EQ(cluster_set, (std::set<int>{0, 1, 2, 3})); // shows all 4 clusters are distinct

        // 4 clusters this time:
        // above water, in water, plus 2 side rooms.
        EXPECT_EQ(prt->portalleafs, 4);
        EXPECT_EQ(prt->portalleafs_real, 4);

        // same portals as transparent water case
        // (since the water is opqaue, it doesn't get a portal)
        ASSERT_EQ(2, prt->portals.size());
        auto underwater_it = std::ranges::find_if(prt->portals, [&](const prtfile_portal_t &portal) -> bool {
            return portal.winding.directional_equal(portal_underwater);
        });
        auto above_it = std::ranges::find_if(prt->portals,
            [&](const prtfile_portal_t &portal) -> bool { return portal.winding.directional_equal(portal_above); });

        ASSERT_NE(underwater_it, prt->portals.end());
        ASSERT_NE(above_it, prt->portals.end());

        EXPECT_EQ(underwater_it->leafnums, (twosided<int>{cluster_below_water, cluster_lower_corridor}));
        EXPECT_EQ(above_it->leafnums, (twosided<int>{cluster_above_water, cluster_upper_corridor}));
    }
}

TEST(testmapsQ1, faceCrossingInteriorFill)
{
    const qvec3d in_pocket{-20, -20, 3};
    const qvec3d in_void{1024, 1024, 1024};

    const qvec3d face_above_pocket{-16, -20, 12};
    const qvec3d face_in_pocket{-16, -20, 4};

    {
        const auto [bsp, bspx, prt] = LoadTestmapQ1("deprecated/missing_face_simple.map");

        {
            SCOPED_TRACE("the pocket gets filled to solid by default");
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], in_void));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], in_pocket));
        }
        {
            SCOPED_TRACE("the faces in the pocket get deleted");
            EXPECT_FALSE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], face_in_pocket));
            EXPECT_TRUE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], face_above_pocket));
        }
    }

    {
        const auto [bsp, bspx, prt] = LoadTestmapQ1("deprecated/missing_face_simple.map", {"-nofill"});

        {
            SCOPED_TRACE("with -nofill, the pocket stays CONTENTS_EMPTY");
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], in_pocket));
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], in_void));
        }
        {
            SCOPED_TRACE("the faces in the pocket get kept");
            EXPECT_TRUE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], face_in_pocket));
            EXPECT_TRUE(BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], face_above_pocket));
        }
    }
}

TEST(testmapsQ1, onlyents)
{
    // copy the reference .bsp from the "testmaps/compiled" subdir into "testmaps" where it's gitignored
    auto orig_bsp_path = std::filesystem::path(testmaps_dir) / "compiled" / "q1_detail_fence2.bsp";
    auto copy_bsp_path = std::filesystem::path(testmaps_dir) / "q1_detail_fence2.bsp";
    ASSERT_TRUE(std::filesystem::copy_file(orig_bsp_path, copy_bsp_path, std::filesystem::copy_options::overwrite_existing));

    // do an onlyents compile of testmaps/q1_detail_fence2.bsp, patching it with modified entdata from
    // q1_detail_fence2_onlyents.map
    const auto [bsp, bspx, prt] = LoadTestmap(
        std::filesystem::path(testmaps_dir) / "q1_detail_fence2_onlyents.map",
        copy_bsp_path,
        {"-onlyents"});

    // difference from q1_detail_fence2_onlyents.map:
    // - "_tb_def" is removed
    // - brushes are removed
    // - func_detail_illusionary/func_detail_fence are removed
    //
    // differences from compiled/q1_detail_fence2.bsp:
    // - worldspawn message
    // - info_player_start position
    EXPECT_EQ(bsp.dentdata, R"({
"mapversion" "220"
"classname" "worldspawn"
"wad" "deprecated/free_wad.wad;deprecated/fence.wad;deprecated/origin.wad;deprecated/hintskip.wad"
"_wateralpha" "0.5"
"message" "Edited message"
}
{
"classname" "info_player_start"
"origin" "64 -112 98"
}
)");
}

TEST(testmapsQ1, dentdata)
{
    const auto [bsp, bspx, prt] = LoadTestmap("q1_detail_fence2.map");

    // basic test of how the .map gets converted into bsp.dentdata
    // - comments are removed
    // - "_tb_def" is removed
    // - brushes are removed
    // - func_detail_illusionary/func_detail_fence are removed

    EXPECT_EQ(bsp.dentdata, R"({
"mapversion" "220"
"classname" "worldspawn"
"wad" "deprecated/free_wad.wad;deprecated/fence.wad;deprecated/origin.wad;deprecated/hintskip.wad"
"_wateralpha" "0.5"
}
{
"classname" "info_player_start"
"origin" "64 -112 88"
}
)");
}

TEST(testmapsQ1, orderedRepeatedKeys)
{
    // Quake's ED_ParseEdict applies an entity's lines in order (an "angle" line is turned into "angles"
    // "0 <yaw> 0"), so a repeated key and the lines between its occurrences reach the lump as written,
    // from a normal compile and from -onlyents. Keys are compared exactly: "Targetname" is its own line.
    const std::string expected = R"({
"mapversion" "220"
"classname" "worldspawn"
"wad" "deprecated/free_wad.wad"
"message" "first message"
"_wateralpha" "0.5"
"message" "second message"
}
{
"classname" "info_player_start"
"origin" "56 -208 136"
}
{
"classname" "info_teleport_destination"
"origin" "56 -208 160"
"angle" "0"
"angles" "0 90 0"
"angle" "195"
"targetname" "dest"
"Targetname" "Dest"
}
{
"classname" "func_door"
"angle" "90"
"angle" "-1"
"targetname" "lift"
"targetname" "lift2"
"model" "*1"
}
{
"classname" "misc_ordered_alias"
"origin" "56 -208 180"
"message" "own"
}
)";
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_ordered_repeated_keys.map");
    {
        SCOPED_TRACE("normal compile");
        EXPECT_EQ(bsp.dentdata, expected);
    }
    {
        SCOPED_TRACE("-onlyents into a copy of that BSP: the entity lump only, the same lines");
        const auto compiled = std::filesystem::path(testmaps_dir) / "q1_ordered_repeated_keys.bsp";
        const auto copy = std::filesystem::path(testmaps_dir) / "q1_ordered_repeated_keys_onlyents.bsp";
        ASSERT_TRUE(std::filesystem::copy_file(compiled, copy, std::filesystem::copy_options::overwrite_existing));
        const auto [onlyents, onlyents_bspx, onlyents_prt] = LoadTestmap(
            std::filesystem::path(testmaps_dir) / "q1_ordered_repeated_keys.map", copy, {"-onlyents"});
        EXPECT_EQ(onlyents.dentdata, expected);

        // the geometry is the normal compile's, untouched
        EXPECT_EQ(bsp.dfaces.size(), onlyents.dfaces.size());
        EXPECT_EQ(bsp.dmodels.size(), onlyents.dmodels.size());
        EXPECT_EQ(bsp.dvertexes, onlyents.dvertexes);
        EXPECT_EQ(bsp.dsurfedges, onlyents.dsurfedges);
    }
}

TEST(testmapsQ1, orderedRepeatedKeysAliasDef)
{
    // an alias def fills only the keys the entity did not write, decided against the entity as written: the
    // def's repeated "noise" ends with its last value, and the entity's own "message" stays
    const auto def = std::filesystem::path(testmaps_dir) / "q1_ordered_repeated_keys.def";
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_ordered_repeated_keys.map", {"-aliasdef", def.string()});
    auto ents = EntData_Parse(bsp);
    ASSERT_EQ(5, ents.size());
    EXPECT_EQ(ents[4].get_pairs(), (keyvalues_t{{"classname", "info_notnull"}, {"origin", "56 -208 180"},
                                       {"message", "own"}, {"noise", "second"}}));
}

TEST(testmapsQ1, cliphull2ThinFragmentSplit)
{
    // a hull 2 brush fragment that is thinner than 0.1 on one side of a split must still be
    // split, not kept whole on the other side, or the child it is missing from becomes empty.
    // -tjunc none: with the default (mwt), one of the small brushes' hull 0 faces gets a
    // 0.035-unit spike (a vertex visited twice), which CheckBsp reports; that is unrelated to
    // the clip hulls tested here, which T-junction fixing does not touch.
    for (const std::vector<std::string> &extra_args : {std::vector<std::string>{"-leaktest", "-tjunc", "none"},
             std::vector<std::string>{"-leaktest", "-tjunc", "none", "-forcegoodtree"}}) {
        SCOPED_TRACE(extra_args.back());

        // -leaktest throws if any hull leaks
        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_cliphull2_thin_fragment_split.map", extra_args);

        // points in the middle of the hall wall where the hull 2 leak crossed it: the first is
        // the crack left by the 0.1 early-out, the second the one left by the 0.1 midwinding clip
        // (hull 2 coordinates, i.e. player origin; both are deep inside the expanded wall)
        const qvec3d wall_crossing_1{94.281089, 709.496103, 533.12};
        const qvec3d wall_crossing_2{142.074073, 738.287188, 533.105};
        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 2, &bsp.dmodels[0], wall_crossing_1));
        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 2, &bsp.dmodels[0], wall_crossing_2));

        // the same wall in the point hull, 16 units deep in the 32-unit wall
        const qvec3d wall_middle{94.281089, 709.496103, 533.12};
        EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], wall_middle)->contents);

        // the light is inside the hall and stays reachable in every hull
        const qvec3d light_origin{-105.055035, -702.129458, -4.023305};
        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], light_origin)->contents);
        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 1, &bsp.dmodels[0], light_origin));
        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 2, &bsp.dmodels[0], light_origin));
    }
}

TEST(testmapsQ1, cliphullBevelDuplicatesFace)
{
    // an edge bevel that lies on one of the brush's own faces must not be added as a second side:
    // in the clip hulls the two coincident sides clip each other's windings away and the expanded
    // brush is left open. The elbow here is ~4180 units from the origin, where the bevel's plane
    // differs from the face's by more than DIST_EPSILON in `dist` although they are the same
    // plane to 2e-5 over the brush.
    for (const std::vector<std::string> &extra_args :
        {std::vector<std::string>{"-leaktest"}, std::vector<std::string>{"-leaktest", "-forcegoodtree"}}) {
        SCOPED_TRACE(extra_args.back());

        // -leaktest throws if any hull leaks
        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_cliphull_bevel_duplicates_face.map", extra_args);
        const dmodelh2_t *world = &bsp.dmodels[0];

        // the middle of each leg of the elbow, 14 units deep: solid in every hull
        for (const qvec3d &inside : {qvec3d{3131.522135, -2792.461643, 551.288211},
                 qvec3d{3109.637284, -2756.039134, 631.203504}}) {
            SCOPED_TRACE(fmt::format("inside {}", inside));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, world, inside)->contents);
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 1, world, inside));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 2, world, inside));
        }

        // origins at which the hull 1 box (-16 -16 -24)..(16 16 32) is 16 units clear of the elbow
        for (const qvec3d &clear : {qvec3d{3175.053317, -2763.946286, 530.992629},
                 qvec3d{3178.667298, -2769.960961, 553.943943}}) {
            SCOPED_TRACE(fmt::format("hull 1 clear {}", clear));
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 1, world, clear));
        }

        // origins at which the hull 2 box (-32 -32 -24)..(32 32 64) is 18 to 34 units clear of it
        for (const qvec3d &clear : {qvec3d{3063.442026, -2857.784885, 523.975708},
                 qvec3d{3192.011351, -2745.570697, 508.041315}, qvec3d{3199.239314, -2757.600047, 553.943943},
                 qvec3d{3168.369749, -2706.224465, 522.075157}}) {
            SCOPED_TRACE(fmt::format("hull 2 clear {}", clear));
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 2, world, clear));
        }

        // the player start is in the open room in every hull
        const qvec3d player_start{2942.258134, -2694.9331, 506.262427};
        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindLeafAtPoint(&bsp, world, player_start)->contents);
        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 1, world, player_start));
        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 2, world, player_start));
    }
}

TEST(testmapsQ1, sliverFragmentPhantomSolid)
{
    // SplitBrush splits off a brush fragment thinner than 0.1 (see cliphull2ThinFragmentSplit), so
    // CheckSplitBrush must accept the planes that bound such a fragment: if it refuses every plane
    // that would cut the node volume thinner than 0.1, the fragment is never carved out of its
    // node, and the whole leaf it ends up in becomes solid. That leaf is air above the pipe here
    // (hull 0 only; the clip hulls were not affected), and the faces under it are not drawn.
    // Exit status 0 and "no leak" both held while this was broken, so neither is tested alone.
    // -tjunc none, as in cliphull2ThinFragmentSplit: with the default (mwt) two of the cells' faces
    // get a 0.03-unit spike (a vertex visited twice), which CheckBsp reports. Upstream alpha11
    // writes the same spikes on this map; they are not what is tested here.
    for (const std::vector<std::string> &extra_args : {std::vector<std::string>{"-leaktest", "-tjunc", "none"},
             std::vector<std::string>{"-leaktest", "-tjunc", "none", "-forcegoodtree"}}) {
        SCOPED_TRACE(extra_args.back());

        // -leaktest throws if any hull leaks
        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_brushbsp_sliver_fragment_phantom_solid.map", extra_args);
        const dmodelh2_t *world = &bsp.dmodels[0];

        // the centre of each of the four cells, 6 units inside every one of its planes
        for (const qvec3d &inside : {qvec3d{1715.368212, -455.716266, -159.996169},
                 qvec3d{1727.354891, -454.583845, -159.980881}, qvec3d{1739.181895, -452.329045, -159.950439},
                 qvec3d{1750.744349, -448.971860, -159.905115}}) {
            SCOPED_TRACE(fmt::format("inside {}", inside));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, world, inside)->contents);
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 1, world, inside));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 2, world, inside));
        }

        // air: 2 units above the top face of cells 1, 2 and 3 along that face's own normal, and two
        // points 2.5 units from every brush beside cell 0. No brush of the map contains any of them.
        for (const qvec3d &air : {qvec3d{1727.292385, -454.588701, -127.071320},
                 qvec3d{1739.078334, -452.341728, -127.040984}, qvec3d{1750.600651, -448.996197, -126.995817},
                 qvec3d{1721.72, -458.54, -126.54}, qvec3d{1721.72, -456.54, -126.54}}) {
            SCOPED_TRACE(fmt::format("air {}", air));
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindLeafAtPoint(&bsp, world, air)->contents);
        }

        // the top face of cells 1, 2 and 3 is drawn where the map puts it: centroid and outward normal
        // of the source polygon. (cell 0's is the control: it was drawn while the others were not.)
        const std::pair<qvec3d, qvec3d> tops[] = {
            {{1715.348587, -455.717191, -129.086556}, {-0.000636, 0.000000, 1.000000}},
            {{1727.296191, -454.588461, -129.071317}, {-0.001903, -0.000120, 0.999998}},
            {{1739.084641, -452.341012, -129.040974}, {-0.003153, -0.000358, 0.999995}},
            {{1750.609402, -448.994771, -128.995797}, {-0.004376, -0.000713, 0.999990}}};
        for (const auto &[foot, normal] : tops) {
            SCOPED_TRACE(fmt::format("top face at {}", foot));
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, foot, normal));
        }

        // the player start is in the open room in every hull
        const qvec3d player_start{-3976, 599, -287};
        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindLeafAtPoint(&bsp, world, player_start)->contents);
        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 1, world, player_start));
        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 2, world, player_start));
    }
}

TEST(testmapsQ1, fragmentLeafOutsideBrush)
{
    // a brush fragment gives a leaf its contents only if the leaf is in the brush. Here a fragment a
    // hundredth of a unit thick is left in a leaf that no plane can split any further (the cut
    // would be a winding thinner than 0.02) and that reaches 57 units past the fragment's brush:
    // making that leaf solid puts a sheet of solid in open air above the cells, with a face drawn
    // on each side of it. Nothing leaks and qbsp exits 0, so what is asked is what is drawn.
    // -tjunc none: see sliverFragmentPhantomSolid.
    for (const std::vector<std::string> &extra_args : {std::vector<std::string>{"-leaktest", "-tjunc", "none"},
             std::vector<std::string>{"-leaktest", "-tjunc", "none", "-forcegoodtree"}}) {
        SCOPED_TRACE(extra_args.back());

        // -leaktest throws if any hull leaks
        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_brushbsp_fragment_leaf_outside_brush.map", extra_args);
        const dmodelh2_t *world = &bsp.dmodels[0];

        // the centre of each of the five cells, more than 5 units inside every one of its planes
        for (const qvec3d &inside : {qvec3d{1739.181895, -452.329045, -159.950439},
                 qvec3d{1750.744349, -448.971860, -159.905115}, qvec3d{1782.836262, -432.630905, -159.684499},
                 qvec3d{1792.352129, -425.255171, -159.584920}, qvec3d{2701.680670, 427.198527, -148.079890}}) {
            SCOPED_TRACE(fmt::format("inside {}", inside));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, world, inside)->contents);
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 1, world, inside));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 2, world, inside));
        }

        // two points in open air, 4.7 units from the nearest brush along the normal of the cell face
        // below them: where the sheet was. No face of any kind is drawn there.
        for (const qvec3d &air : {qvec3d{1744.848036, -432.155936, -129.067913},
                 qvec3d{1772.348886, -418.114821, -128.819933}}) {
            SCOPED_TRACE(fmt::format("air {}", air));
            EXPECT_TRUE(BSP_FindFacesAtPoint(&bsp, world, air).empty());
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindLeafAtPoint(&bsp, world, air + qvec3d{0, 0, 1})->contents);
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindLeafAtPoint(&bsp, world, air - qvec3d{0, 0, 1})->contents);
        }

        // and the faces of the cells under it are drawn where the map puts them
        const std::pair<qvec3d, qvec3d> faces[] = {
            {{1735.495854, -437.327789, -133.188041}, {-0.119482, 0.486289, 0.865590}},
            {{1745.629733, -434.385394, -133.148316}, {-0.165789, 0.472844, 0.865409}},
            {{1773.756598, -420.063411, -132.954958}, {-0.294316, 0.407399, 0.864525}},
            {{1782.096752, -413.598970, -132.867683}, {-0.332426, 0.377860, 0.864127}}};
        for (const auto &[foot, normal] : faces) {
            SCOPED_TRACE(fmt::format("cell face at {}", foot));
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, foot, normal));
        }
    }
}

TEST(testmapsQ1, leafGuardKeepsMaterial)
{
    // the other side of fragmentLeafOutsideBrush: LeafNode's rule (a brush fragment gives a leaf its
    // contents only if the middle of the leaf is inside the fragment's brush) must not take away
    // material the map has. One sealed room: fragments 0.012 thick of thicker brushes (a brick that
    // closes a window to the void and stands proud of the wall, three overlapping boxes whose tops
    // differ, a bank beside a pool) and whole brushes 0.06 thick (an oblique skin on a ramp, a plate
    // that is the ONLY thing closing a second window, a free fin, a film of water). The rule drops
    // five fragments here; every solid and liquid stays, the room stays sealed, and the air in the
    // plane of each thin piece stays empty. Without the rule the air beside the proud brick is solid;
    // releases 1.4502 / 1.4505 and upstream 2.0.0-alpha11 also put water above the film and a sheet
    // of solid beside the fin. A whole brush thinner than 0.02 units is NOT claimed: see the README.
    const double r = 0.03 * std::sqrt(2.0); // half the skin's thickness, measured along z
    for (const std::vector<std::string> &extra_args :
        {std::vector<std::string>{"-leaktest"}, std::vector<std::string>{"-leaktest", "-forcegoodtree"}}) {
        SCOPED_TRACE(extra_args.back());

        // -leaktest throws if any hull leaks: both windows are closed only by the thin pieces
        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_brushbsp_leaf_guard_keeps_material.map", extra_args);
        const dmodelh2_t *world = &bsp.dmodels[0];
        ASSERT_TRUE(prt.has_value());

        // solid, more than 5 units inside its brush: all three hulls
        for (const qvec3d &inside : {qvec3d{264, 160, 192}, qvec3d{16, -150, 60}, qvec3d{60, 60, 48},
                 qvec3d{132, 132, 48}, qvec3d{210, 210, 90}, qvec3d{-62, 60, 24}}) {
            SCOPED_TRACE(fmt::format("inside {}", inside));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, world, inside)->contents);
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 1, world, inside));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 2, world, inside));
        }

        // the thin material itself, in its middle: the plate, the skin, the 0.012 of box B above box A,
        // the 0.012 of the bank above the water, the fin
        for (const qvec3d &thin : {qvec3d{-160, 255.97, 192}, qvec3d{-40, -150, 96 + r}, qvec3d{210, 210, 96.006},
                 qvec3d{-30, 60, 48.006}, qvec3d{120.03, -100, 112}}) {
            SCOPED_TRACE(fmt::format("thin solid {}", thin));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindLeafAtPoint(&bsp, world, thin)->contents);
        }

        // the pool, and the film of water in its middle
        for (const qvec3d &water : {qvec3d{-174, 60, 24}, qvec3d{-174, 60, 47}, qvec3d{-78, 60, 48.042}}) {
            SCOPED_TRACE(fmt::format("water {}", water));
            EXPECT_EQ(CONTENTS_WATER, BSP_FindLeafAtPoint(&bsp, world, water)->contents);
        }

        // air: in the plane of each thin piece but past its outline, and a unit above each top
        for (const qvec3d &air : {qvec3d{120.03, -28, 112}, qvec3d{120.03, 4, 112}, qvec3d{120.03, -100, 200},
                 qvec3d{-40, -70, 96 + r}, qvec3d{-40, -94, 97}, qvec3d{-60, 255.97, 192}, qvec3d{-160, 255.97, 100},
                 qvec3d{255.994, 60, 192}, qvec3d{60, 60, 97}, qvec3d{210, 210, 97}, qvec3d{-30, 60, 49},
                 qvec3d{-78, 60, 49}, qvec3d{-78, 0, 48.042}, qvec3d{-174, 60, 49}}) {
            SCOPED_TRACE(fmt::format("air {}", air));
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindLeafAtPoint(&bsp, world, air)->contents);
        }
        // and nothing is drawn in the air beside the fin or beside the skin
        EXPECT_TRUE(BSP_FindFacesAtPoint(&bsp, world, qvec3d{120.03, 4, 112}).empty());
        EXPECT_TRUE(BSP_FindFacesAtPoint(&bsp, world, qvec3d{-40, -70, 96 + r}).empty());

        // the faces of the thin pieces are drawn where the map puts them
        const double s = std::sqrt(0.5);
        const std::pair<qvec3d, qvec3d> faces[] = {
            {{255.988, 160, 192}, {-1, 0, 0}}, // the proud face of the brick
            {{-160, 255.94, 192}, {0, -1, 0}}, // the plate
            {{-40, -150, 96 + 2 * r}, {-s, 0, s}}, // the skin
            {{60, 60, 96}, {0, 0, 1}}, // box A
            {{210, 210, 96.012}, {0, 0, 1}}, // box B, 0.012 higher
            {{-30, 60, 48.012}, {0, 0, 1}}, // the bank beside the film
            {{120, -100, 112}, {-1, 0, 0}}, // the fin, one side
            {{120.06, -100, 112}, {1, 0, 0}}, // the fin, the other
            {{-174, 60, 48}, {0, 0, 1}}, // the surface of the pool
            {{-78, 60, 48.072}, {0, 0, 1}}}; // the surface of the film
        for (const auto &[foot, normal] : faces) {
            SCOPED_TRACE(fmt::format("face at {}", foot));
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, foot, normal));
        }
    }
}

// ---------------------------------------------------------------------------------------------
// A WHOLE brush thinner than 0.02 units (the "sub-0.02" cases). Every expectation below is read
// off the source: the room is air x,y in [-256,256], z in [0,256] behind walls 16 thick, and each
// test says where its thin brush is. None of them is what an earlier compiler happened to write.
// ---------------------------------------------------------------------------------------------

// a convex brush as half-spaces: a point p is inside when dot(n, p) <= d for every plane
struct sub002_brush_t
{
    std::string texture;
    std::vector<qplane3d> planes;
};

static sub002_brush_t Sub002Box(const qvec3d &lo, const qvec3d &hi, const std::string &texture = "bolt9")
{
    return {texture, {{{1, 0, 0}, hi[0]}, {{-1, 0, 0}, -lo[0]}, {{0, 1, 0}, hi[1]}, {{0, -1, 0}, -lo[1]},
                         {{0, 0, 1}, hi[2]}, {{0, 0, -1}, -lo[2]}}};
}

// a rigid motion of the whole map: turn about z, then move. Thickness is unchanged by it.
struct sub002_xform_t
{
    double yaw_degrees = 0;
    qvec3d offset{0, 0, 0};

    qvec3d turn(const qvec3d &v) const
    {
        const double a = yaw_degrees * Q_PI / 180.0;
        return {v[0] * cos(a) - v[1] * sin(a), v[0] * sin(a) + v[1] * cos(a), v[2]};
    }
    qvec3d point(const qvec3d &p) const { return turn(p) + offset; }
};

enum class sub002_east_t
{
    WALL, // the east wall is whole
    WINDOW // it has a window to the void: y 128..192, z 160..224
};

/**
 * The text of a Quake 1 map: the room, `brushes` inside it, a player start and a light.
 * Each face is written as three points, clockwise seen from outside, as the format wants.
 */
static std::string Sub002MapText(
    std::vector<sub002_brush_t> brushes, sub002_east_t east = sub002_east_t::WALL, const sub002_xform_t &xform = {})
{
    std::vector<sub002_brush_t> all{Sub002Box({-272, -272, -16}, {272, 272, 0}),
        Sub002Box({-272, -272, 256}, {272, 272, 272}), Sub002Box({-272, -272, -16}, {-256, 272, 272}),
        Sub002Box({-272, -272, -16}, {272, -256, 272}), Sub002Box({-272, 256, -16}, {272, 272, 272})};
    if (east == sub002_east_t::WALL) {
        all.push_back(Sub002Box({256, -272, -16}, {272, 272, 272}));
    } else {
        all.push_back(Sub002Box({256, -272, -16}, {272, 128, 272}));
        all.push_back(Sub002Box({256, 192, -16}, {272, 272, 272}));
        all.push_back(Sub002Box({256, 128, -16}, {272, 192, 160}));
        all.push_back(Sub002Box({256, 128, 224}, {272, 192, 272}));
    }
    for (auto &brush : brushes) {
        all.push_back(std::move(brush));
    }

    const auto wad = (std::filesystem::path(testmaps_dir) / "deprecated" / "free_wad.wad").generic_string();
    std::string text =
        fmt::format("// Game: Quake\n// Format: Standard\n{{\n\"classname\" \"worldspawn\"\n\"wad\" \"{}\"\n", wad);
    for (const auto &brush : all) {
        text += "{\n";
        for (const auto &plane : brush.planes) {
            const qvec3d n = qv::normalize(plane.normal);
            const qvec3d o = xform.point(n * (plane.dist / qv::length(plane.normal)));
            const qvec3d a = fabs(n[2]) < 0.9 ? qvec3d{0, 0, 1} : qvec3d{1, 0, 0};
            const qvec3d u = qv::normalize(qv::cross(n, a));
            const qvec3d v = qv::cross(n, u);
            // (p0 - p1) x (p2 - p1) is the outward normal: u x v = n
            const qvec3d p0 = o + xform.turn(u) * 64.0;
            const qvec3d p2 = o + xform.turn(v) * 64.0;
            text += fmt::format(
                "( {:.10f} {:.10f} {:.10f} ) ( {:.10f} {:.10f} {:.10f} ) ( {:.10f} {:.10f} {:.10f} ) {} 0 0 0 1 1\n",
                p0[0], p0[1], p0[2], o[0], o[1], o[2], p2[0], p2[1], p2[2], brush.texture);
        }
        text += "}\n";
    }
    const qvec3d start = xform.point({-200, -200, 40});
    const qvec3d light = xform.point({-200, -200, 200});
    text += fmt::format(
        "}}\n{{\n\"classname\" \"info_player_start\"\n\"origin\" \"{} {} {}\"\n}}\n", start[0], start[1], start[2]);
    text += fmt::format(
        "{{\n\"classname\" \"light\"\n\"origin\" \"{} {} {}\"\n\"light\" \"300\"\n}}\n", light[0], light[1], light[2]);
    return text;
}

struct sub002_paths_t
{
    std::filesystem::path map, bsp, prt, pts;
};

// a directory nothing has compiled into: a .prt or .pts left by an earlier compile must not decide a
// result. An earlier directory is removed when it can be; it cannot always (on Windows the log of the
// compile before this one is still open inside it), so the directory is numbered and the first
// number that is free is taken.
static sub002_paths_t Sub002Paths(const std::string &name)
{
    static int serial = 0;
    const auto base = std::filesystem::temp_directory_path() / "ericw-tools-tests-sub002";
    std::filesystem::path dir;
    do {
        dir = base / fmt::format("{}-{}", name, serial++);
        std::error_code ignored;
        std::filesystem::remove_all(dir, ignored);
    } while (std::filesystem::exists(dir));
    std::filesystem::create_directories(dir);
    return {dir / (name + ".map"), dir / (name + ".bsp"), dir / (name + ".prt"), dir / (name + ".pts")};
}

static std::tuple<mbsp_t, bspxentries_t, std::optional<prtfile_t>> Sub002Compile(
    const std::string &name, const std::string &text, const std::vector<std::string> &extra_args)
{
    const auto paths = Sub002Paths(name);
    std::ofstream(paths.map) << text;
    return LoadTestmap(paths.map, paths.bsp, extra_args);
}

static const std::vector<std::vector<std::string>> sub002_tree_modes{{"-leaktest"}, {"-leaktest", "-forcegoodtree"}};

static int Sub002Contents(const mbsp_t &bsp, int hullnum, const qvec3d &point)
{
    if (hullnum == 0) {
        return BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], point)->contents;
    }
    return BSP_FindContentsAtPoint(&bsp, hullnum, &bsp.dmodels[0], point);
}

// every vertex the BSP wrote is a number, and is in or on the room's shell (which `reach` bounds)
static void Sub002ExpectFiniteVertices(const mbsp_t &bsp, double reach = 273.0)
{
    ASSERT_FALSE(bsp.dvertexes.empty());
    for (const auto &vertex : bsp.dvertexes) {
        for (int axis = 0; axis < 3; axis++) {
            ASSERT_TRUE(std::isfinite(vertex[axis])) << "vertex " << fmt::format("{}", vertex);
            ASSERT_LE(fabs(vertex[axis]), reach) << "vertex " << fmt::format("{}", vertex);
        }
    }
}

// the 36 points of room air the fin defect was measured on: half of them read solid in release 1.4513
static std::vector<qvec3d> Sub002RoomAirGrid()
{
    std::vector<qvec3d> points;
    for (double x : {-192.0, -96.0, 96.0, 192.0}) {
        for (double y : {-192.0, 0.0, 192.0}) {
            for (double z : {32.0, 128.0, 224.0}) {
                points.push_back({x, y, z});
            }
        }
    }
    return points;
}

/**
 * A free fin `t` thick: x 0..t, y -64..64, z 64..160. It touches nothing and seals nothing.
 * `xform` is the motion the map was written with; every point and normal here is given unmoved.
 */
static void Sub002CheckFin(
    const mbsp_t &bsp, const std::optional<prtfile_t> &prt, double t, const sub002_xform_t &xform = {})
{
    const dmodelh2_t *world = &bsp.dmodels[0];
    const bool moved = xform.yaw_degrees != 0 || xform.offset != qvec3d{0, 0, 0};

    ASSERT_TRUE(prt.has_value());
    EXPECT_FALSE(prt->portals.empty());
    if (!moved) {
        Sub002ExpectFiniteVertices(bsp);
    }

    // the room's air stays air, on both sides of the fin
    for (const qvec3d &air : Sub002RoomAirGrid()) {
        SCOPED_TRACE(fmt::format("room air {}", air));
        EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, xform.point(air)));
    }

    // the fin's material stays: its middle plane, well inside its outline
    for (const qvec3d &inside :
        {qvec3d{t / 2, 0, 112}, qvec3d{t / 2, -40, 80}, qvec3d{t / 2, 40, 144}, qvec3d{t / 2, 0, 150}}) {
        SCOPED_TRACE(fmt::format("fin material {}", inside));
        EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, xform.point(inside)));
    }

    // the same thin slab, past the fin's y ends and its z ends: air
    for (const qvec3d &past :
        {qvec3d{t / 2, 80, 112}, qvec3d{t / 2, -80, 112}, qvec3d{t / 2, 0, 48}, qvec3d{t / 2, 0, 176},
            qvec3d{t / 2, 200, 112}, qvec3d{t / 2, -200, 32}, qvec3d{t / 2, 0, 240}, qvec3d{t / 2, 80, 176}}) {
        SCOPED_TRACE(fmt::format("slab air {}", past));
        EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, xform.point(past)));
    }

    // both broad faces are drawn, each facing out, over the fin's outline and not past it
    for (const auto &[x, normal] :
        {std::pair<double, qvec3d>{0, {-1, 0, 0}}, std::pair<double, qvec3d>{t, {1, 0, 0}}}) {
        for (const qvec3d &on : {qvec3d{x, 0, 112}, qvec3d{x, -62, 66}, qvec3d{x, 62, 158}, qvec3d{x, -62, 158}}) {
            SCOPED_TRACE(fmt::format("fin face at {} facing {}", on, normal));
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, xform.point(on), xform.turn(normal)));
        }
        for (const qvec3d &off : {qvec3d{x, -70, 112}, qvec3d{x, 70, 112}, qvec3d{x, 0, 58}, qvec3d{x, 0, 166}}) {
            SCOPED_TRACE(fmt::format("no face at {}", off));
            EXPECT_TRUE(BSP_FindFacesAtPoint(&bsp, world, xform.point(off)).empty());
        }
    }

    if (moved) {
        return; // the clip hulls are boxes along the axes: their expectations below are for the unmoved map
    }

    // hull 1 is the fin grown by (-16 -16 -24)..(16 16 32): solid for x in (-16, t + 16), y in (-80, 80),
    // z in (32, 184). hull 2 by (-32 -32 -24)..(32 32 64): x in (-32, t + 32), y in (-96, 96), z in (0, 184).
    // The floor grows to z 24 in both, the ceiling down to z 224 and z 192. Every point is 4 units or more
    // from each of those bounds.
    const std::pair<qvec3d, std::array<int, 2>> clip[] = {{{t / 2, 0, 112}, {CONTENTS_SOLID, CONTENTS_SOLID}},
        {{-12, 0, 112}, {CONTENTS_SOLID, CONTENTS_SOLID}}, {{12, 70, 40}, {CONTENTS_SOLID, CONTENTS_SOLID}},
        {{-24, 0, 112}, {CONTENTS_EMPTY, CONTENTS_SOLID}}, {{24, 88, 112}, {CONTENTS_EMPTY, CONTENTS_SOLID}},
        {{t / 2, 0, 28}, {CONTENTS_EMPTY, CONTENTS_SOLID}}, {{-40, 0, 112}, {CONTENTS_EMPTY, CONTENTS_EMPTY}},
        {{40, 0, 112}, {CONTENTS_EMPTY, CONTENTS_EMPTY}}, {{t / 2, 104, 112}, {CONTENTS_EMPTY, CONTENTS_EMPTY}},
        {{t / 2, -104, 112}, {CONTENTS_EMPTY, CONTENTS_EMPTY}}, {{t / 2, 0, 188}, {CONTENTS_EMPTY, CONTENTS_EMPTY}},
        {{-200, -200, 40}, {CONTENTS_EMPTY, CONTENTS_EMPTY}}, {{200, 200, 40}, {CONTENTS_EMPTY, CONTENTS_EMPTY}},
        {{200, -200, 100}, {CONTENTS_EMPTY, CONTENTS_EMPTY}}};
    for (const auto &[point, expected] : clip) {
        SCOPED_TRACE(fmt::format("clip hulls at {}", point));
        EXPECT_EQ(expected[0], Sub002Contents(bsp, 1, point));
        EXPECT_EQ(expected[1], Sub002Contents(bsp, 2, point));
    }
    EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, {-200, -200, 40})); // the player start
}

/**
 * The east wall (x 256..272) has a window to the void, y 128..192, z 160..224, closed ONLY by a
 * plate `t` thick on the inside of the wall: x 256-t..256, y 112..208, z 144..240.
 */
static void Sub002CheckPlate(const mbsp_t &bsp, const std::optional<prtfile_t> &prt, double t)
{
    const dmodelh2_t *world = &bsp.dmodels[0];
    const double mid = 256 - t / 2;

    // sealed: -leaktest did not throw, and the portal file is this compile's own
    ASSERT_TRUE(prt.has_value());
    EXPECT_FALSE(prt->portals.empty());
    Sub002ExpectFiniteVertices(bsp);

    // the player start has room around it: empty in all three hulls
    for (int hullnum = 0; hullnum < 3; hullnum++) {
        EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, hullnum, {-200, -200, 40})) << "hull " << hullnum;
    }

    // the plate's own material, in its middle plane: over the window and over the wall around it
    for (const qvec3d &inside : {qvec3d{mid, 160, 192}, qvec3d{mid, 132, 164}, qvec3d{mid, 188, 220},
             qvec3d{mid, 120, 150}, qvec3d{mid, 200, 232}}) {
        SCOPED_TRACE(fmt::format("plate material {}", inside));
        EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, inside));
    }

    // a room sealed by filling it with solid is not sealed: the air in front of the plate, the air
    // of the same thin slab past the plate's outline, and the room, are all still air
    std::vector<qvec3d> airs{{256 - t - 0.5, 160, 192}, {255 - t, 160, 192}, {240, 160, 192}, {mid, 100, 192},
        {mid, 220, 192}, {mid, 160, 130}, {mid, 160, 250}, {mid, 0, 128}, {mid, -200, 32}, {mid, 240, 16}};
    for (const qvec3d &air : Sub002RoomAirGrid()) {
        airs.push_back(air);
    }
    for (const qvec3d &air : airs) {
        SCOPED_TRACE(fmt::format("air {}", air));
        EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, air));
    }

    // the wall is still a wall, and the void behind the window is filled
    EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, {264, 0, 128}));
    EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, {264, 160, 192}));

    // the plate's inner face is drawn in its own plane, facing the room, over the plate's outline
    for (const qvec3d &on :
        {qvec3d{256 - t, 160, 192}, qvec3d{256 - t, 114, 146}, qvec3d{256 - t, 206, 238}, qvec3d{256 - t, 114, 238}}) {
        SCOPED_TRACE(fmt::format("plate face at {}", on));
        EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, on, {-1, 0, 0}));
    }
    // past the outline the wall's face is the one drawn, in the wall's plane
    for (const qvec3d &on : {qvec3d{256, 100, 192}, qvec3d{256, 160, 130}, qvec3d{256, 0, 128}}) {
        SCOPED_TRACE(fmt::format("wall face at {}", on));
        const mface_t *face = BSP_FindFaceAtPoint(&bsp, world, on, {-1, 0, 0});
        ASSERT_NE(nullptr, face);
        EXPECT_NEAR(256.0, Face_Centroid(&bsp, face)[0], 0.001);
    }
}

TEST(testmapsQ1, sub002FreeFin)
{
    // a WHOLE brush 0.012 units thick, free in a room. Its side planes cut the 0.012 slab it lies
    // in by a strip 0.012 wide and as long as the room: SplitBrush and CheckSplitBrush used to call
    // that strip "tiny" (fewer than three edges over 0.02) and refuse the cut, so the slab stayed
    // one leaf from wall to wall and the fin's contents were given to all of it. Release 1.4513:
    // exit 0, no leak, and 18 of the 36 room-air points solid, in both tree modes.
    for (const auto &extra_args : sub002_tree_modes) {
        SCOPED_TRACE(extra_args.back());
        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_brushbsp_sub002_free_fin.map", extra_args);
        Sub002CheckFin(bsp, prt, 0.012);
    }
}

TEST(testmapsQ1, sub002PlateSealsWindow)
{
    // a WHOLE brush 0.012 units thick that is the only thing between the room and the void. With
    // the slab left as one leaf (see sub002FreeFin), LeafNode's leaf-in-brush rule found the middle
    // of that leaf outside the plate and dropped it: release 1.4513 reports a leak, exit 1.
    // -leaktest throws if any hull leaks, so loading the map at all is the first assertion.
    for (const auto &extra_args : sub002_tree_modes) {
        SCOPED_TRACE(extra_args.back());
        std::filesystem::remove(std::filesystem::path(testmaps_dir) / "q1_brushbsp_sub002_plate_seals_window.prt");
        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_brushbsp_sub002_plate_seals_window.map", extra_args);
        Sub002CheckPlate(bsp, prt, 0.012);
    }
}

TEST(testmapsQ1, sub002ThicknessLadder)
{
    // the same fin and the same plate, from under the old 0.02 bound to an ordinary brush. 0.0199 and
    // 0.0201 are either side of that bound; 0.03125 is one step of a 1/32 grid.
    for (double t : {0.006, 0.012, 0.0199, 0.0201, 0.03125, 0.06, 1.0}) {
        for (const auto &extra_args : sub002_tree_modes) {
            SCOPED_TRACE(fmt::format("thickness {} {}", t, extra_args.back()));
            {
                SCOPED_TRACE("fin");
                const auto [bsp, bspx, prt] =
                    Sub002Compile("ladder_fin", Sub002MapText({Sub002Box({0, -64, 64}, {t, 64, 160})}), extra_args);
                Sub002CheckFin(bsp, prt, t);
            }
            {
                SCOPED_TRACE("plate");
                std::optional<std::tuple<mbsp_t, bspxentries_t, std::optional<prtfile_t>>> compiled;
                try {
                    compiled = Sub002Compile("ladder_plate",
                        Sub002MapText({Sub002Box({256 - t, 112, 144}, {256, 208, 240})}, sub002_east_t::WINDOW),
                        extra_args);
                } catch (const std::exception &e) {
                    ADD_FAILURE() << "the plate does not seal its window: " << e.what();
                    continue;
                }
                Sub002CheckPlate(std::get<0>(*compiled), std::get<2>(*compiled), t);
            }
        }
    }
}

TEST(testmapsQ1, sub002SplitTolerance)
{
    // where the claim stops, on both sides of PLANESIDE_EPSILON (0.001). Just over it a whole brush
    // is still carved exactly. Under it the brush does not reach past its own far plane and is
    // dropped; that must be an honest loss: the fin puts no solid in the room's air, and the plate's
    // window is reported as the leak it then is, with no portal file. It must never seal by filling.
    for (const auto &extra_args : sub002_tree_modes) {
        SCOPED_TRACE(extra_args.back());
        for (double t : {0.0015, 0.002}) {
            SCOPED_TRACE(fmt::format("thickness {}", t));
            {
                const auto [bsp, bspx, prt] =
                    Sub002Compile("tolerance_fin", Sub002MapText({Sub002Box({0, -64, 64}, {t, 64, 160})}), extra_args);
                Sub002CheckFin(bsp, prt, t);
            }
            const auto [bsp, bspx, prt] = Sub002Compile("tolerance_plate",
                Sub002MapText({Sub002Box({256 - t, 112, 144}, {256, 208, 240})}, sub002_east_t::WINDOW), extra_args);
            Sub002CheckPlate(bsp, prt, t);
        }

        const double under = 0.0005;
        {
            const auto [bsp, bspx, prt] =
                Sub002Compile("under_fin", Sub002MapText({Sub002Box({0, -64, 64}, {under, 64, 160})}), extra_args);
            ASSERT_TRUE(prt.has_value());
            std::vector<qvec3d> airs{
                {under / 2, 80, 112}, {under / 2, 0, 48}, {under / 2, 200, 112}, {-1, 0, 112}, {1, 0, 112}};
            for (const qvec3d &air : Sub002RoomAirGrid()) {
                airs.push_back(air);
            }
            for (const qvec3d &air : airs) {
                SCOPED_TRACE(fmt::format("air {}", air));
                EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, air));
            }
        }
        const auto paths = Sub002Paths("under_plate");
        std::ofstream(paths.map) << Sub002MapText(
            {Sub002Box({256 - under, 112, 144}, {256, 208, 240})}, sub002_east_t::WINDOW);
        auto compile = [&]() { LoadTestmap(paths.map, paths.bsp, extra_args); };
        EXPECT_THAT(compile,
            testing::ThrowsMessage<std::exception>(testing::HasSubstr("Aborting because -leaktest was used.")));
        EXPECT_FALSE(std::filesystem::exists(paths.prt));
    }
}

TEST(testmapsQ1, sub002MovedFin)
{
    // the fin again, 0.012 thick, with the whole map turned 30 degrees about z and moved off the
    // grid: no plane of the fin or of the room is axial, so an axis-aligned shortcut cannot be what
    // makes the fin right. Hull 0 only (the clip hulls grow along the axes).
    const sub002_xform_t xform{30.0, {40.5, -17.25, 8}};
    for (const auto &extra_args : sub002_tree_modes) {
        SCOPED_TRACE(extra_args.back());
        const auto [bsp, bspx, prt] = Sub002Compile("moved_fin",
            Sub002MapText({Sub002Box({0, -64, 64}, {0.012, 64, 160})}, sub002_east_t::WALL, xform), extra_args);
        Sub002CheckFin(bsp, prt, 0.012, xform);
    }
}

TEST(testmapsQ1, sub002CrossingFins)
{
    // two fins `t` thick crossing at right angles: x 0..t, y -64..64 and x -64..64, y 0..t, both z 64..160. Each
    // is carved out of its slab, and the room's air, both fins' material, the air of each slab past the fin's ends
    // and the column t x t where the two slabs cross, above and below the fins, are asserted.
    //
    // NEW_990 (ERICW #4). The column is source air and BrushBSP carves it correctly (it reads EMPTY with -nofill),
    // but every portal of a leaf thinner than 0.2 units in two directions is "tiny" to the portal code
    // (WindingIsTiny, EDGE_LENGTH_EPSILON) and was dropped, so no flood could reach the leaf and the outside
    // filling made it SOLID: a phantom column t x t, 0.012 x 0.012 in the reproducer. The tiny pieces are now kept
    // as openings for the fills only (KeepTinyPortalForFill; KeepThinLeavesOpen reads them, for a leaf with no
    // portal of its own), never drawn, never linked, so what the floods, the leak test, VIS and the portal file
    // see is what it was. 0.002 .. 0.012 are
    // narrower than a drawable face (DEFAULT_ON_EPSILON), 0.15 is drawable and was kept open before. (Measured
    // with 1.4556: the column read SOLID for every t from 0.002 to 0.1 and EMPTY from 0.12; no other face or
    // leaf differs. Thicknesses 0.03..0.08 are left out because LoadTestmap's CheckBsp rejects 3-5 zero-area faces
    // of the T-junction pass there, in the old compiler and the new one alike.)
    for (const double t : {0.002, 0.006, 0.012, 0.15}) {
        for (const auto &extra_args : sub002_tree_modes) {
            SCOPED_TRACE(fmt::format("thickness {} {}", t, extra_args.back()));
            const auto [bsp, bspx, prt] = Sub002Compile("crossing_fins",
                Sub002MapText({Sub002Box({0, -64, 64}, {t, 64, 160}), Sub002Box({-64, 0, 64}, {64, t, 160})}),
                extra_args);
            const dmodelh2_t *world = &bsp.dmodels[0];
            ASSERT_TRUE(prt.has_value());
            Sub002ExpectFiniteVertices(bsp);

            for (const qvec3d &air : Sub002RoomAirGrid()) {
                SCOPED_TRACE(fmt::format("room air {}", air));
                EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, air));
            }
            for (const qvec3d &inside : {qvec3d{t / 2, 40, 112}, qvec3d{t / 2, -40, 80}, qvec3d{40, t / 2, 112},
                     qvec3d{-40, t / 2, 144}, qvec3d{t / 2, t / 2, 112}}) {
                SCOPED_TRACE(fmt::format("fin material {}", inside));
                EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, inside));
            }
            for (const qvec3d &past : {qvec3d{t / 2, 80, 112}, qvec3d{t / 2, -80, 112}, qvec3d{80, t / 2, 112},
                     qvec3d{-80, t / 2, 112}, qvec3d{t / 2, 40, 48}, qvec3d{t / 2, -40, 176}, qvec3d{40, t / 2, 48},
                     qvec3d{-40, t / 2, 176}}) {
                SCOPED_TRACE(fmt::format("slab air {}", past));
                EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, past));
            }
            // the column the slabs share, under the crossing and over it (and at its edges)
            for (const qvec3d &column : {qvec3d{t / 2, t / 2, 48}, qvec3d{t / 2, t / 2, 176},
                     qvec3d{t / 2, t / 2, 8}, qvec3d{t / 2, t / 2, 248}, qvec3d{0.1 * t, 0.9 * t, 40},
                     qvec3d{0.9 * t, 0.1 * t, 170}}) {
                SCOPED_TRACE(fmt::format("column {}", column));
                EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, column));
            }
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, {0, 40, 112}, {-1, 0, 0}));
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, {t, -40, 112}, {1, 0, 0}));
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, {40, 0, 112}, {0, -1, 0}));
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, {-40, t, 112}, {0, 1, 0}));
            EXPECT_TRUE(BSP_FindFacesAtPoint(&bsp, world, {0, 40, 48}).empty());
        }
    }
}

TEST(testmapsQ1, sub002HairlineVoid)
{
    // NEW_990 (ERICW #4), the controls that keep the repair's scope honest. An air gap `t` wide between two plates,
    // x 0..t, y -32..32, z 96..160.
    // CLOSED on every side (caps over and under it, a brush at each end): nothing reaches it, so it is filled, as it
    // always was.
    // OPEN at the top (the top cap left out): a slit of source air that the room's air reaches through a tiny portal
    // 0.012 wide. It is NOT the crossing column's case: it has portals of its own (its two big faces, against the
    // plates), so opening it would draw those faces, and the same rule applied to every gap between near-coincident
    // brushes turned q2_missing_faces.map's 2,080 faces into 9,800. It stays filled, as in every earlier release, and
    // its reading is recorded without being asserted (README, Known limits).
    const double t = 0.012;
    for (const bool open_top : {false, true}) {
        for (const auto &extra_args : sub002_tree_modes) {
            SCOPED_TRACE(fmt::format("{} {}", open_top ? "open top" : "closed", extra_args.back()));
            std::vector<sub002_brush_t> brushes{Sub002Box({-32, -32, 96}, {0, 32, 160}),
                Sub002Box({t, -32, 96}, {32 + t, 32, 160}), Sub002Box({-32, -32, 80}, {32 + t, 32, 96}),
                Sub002Box({-32, -48, 80}, {32 + t, -32, 176}), Sub002Box({-32, 32, 80}, {32 + t, 48, 176})};
            if (!open_top) {
                brushes.push_back(Sub002Box({-32, -32, 160}, {32 + t, 32, 176}));
            }
            const auto [bsp, bspx, prt] =
                Sub002Compile("hairline_void", Sub002MapText(std::move(brushes)), extra_args);
            ASSERT_TRUE(prt.has_value());
            for (const qvec3d &air : Sub002RoomAirGrid()) {
                SCOPED_TRACE(fmt::format("room air {}", air));
                EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, air));
            }
            EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, {-16, 0, 128})); // a plate
            if (!open_top) {
                for (const qvec3d &gap : {qvec3d{t / 2, 0, 128}, qvec3d{t / 2, 20, 110}, qvec3d{t / 2, -20, 150}}) {
                    SCOPED_TRACE(fmt::format("closed gap {}", gap));
                    EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, gap));
                }
            } else {
                testing::Test::RecordProperty(
                    fmt::format("open_slit_reading{}", extra_args.size() > 1 ? "_forcegoodtree" : ""),
                    Sub002Contents(bsp, 0, {t / 2, 0, 128}) == CONTENTS_EMPTY ? "EMPTY" : "not EMPTY (source: air)");
            }
        }
    }
}

TEST(testmapsQ1, zeroThicknessBrushIsCarved)
{
    // NEW_990 (ERICW #5). A brush whose two opposite faces coincide (x <= 0 and x >= 0) segfaulted qbsp while it
    // built hull 1 (ChopBrushes, exit 139, no BSP, a stale portal file) in 1.4513..1.4535 and upstream
    // 2.0.0-alpha11; from the NEW_377 winding repairs (1.4556) it is dropped from every hull: no solid left
    // in the air, no crash. Since NEW_1036 it is refused by name where the map is read
    // (zeroThicknessBrushIsRefusedByName). A zero-thickness brush is not a wall: the editor does not write one.
    // The air on both sides of the plane is asserted in hulls 0, 1 and 2: where the expanded brush would have been.
    const std::vector<std::pair<std::string, sub002_xform_t>> frames{
        {"axial", sub002_xform_t{}}, {"turned", sub002_xform_t{30.0, {40.5, -17.25, 8}}}};
    for (const auto &[frame, xform] : frames) {
        for (const auto &extra_args : sub002_tree_modes) {
            SCOPED_TRACE(fmt::format("{} {}", frame, extra_args.back()));
            const auto [bsp, bspx, prt] = Sub002Compile("zero_thickness",
                Sub002MapText({Sub002Box({0, -64, 64}, {0, 64, 160})}, sub002_east_t::WALL, xform), extra_args);
            ASSERT_TRUE(prt.has_value()) << "the room leaked, or no portal file was written";
            Sub002ExpectFiniteVertices(bsp, 400.0);
            for (const qvec3d &local : {qvec3d{0, 0, 112}, qvec3d{0.01, 0, 112}, qvec3d{-0.01, 30, 100},
                     qvec3d{0, -60, 150}, qvec3d{8, 0, 112}, qvec3d{-8, 0, 112}, qvec3d{24, 0, 112}}) {
                const qvec3d point = xform.point(local);
                SCOPED_TRACE(fmt::format("point {}", point));
                for (int hull = 0; hull <= 2; hull++) {
                    EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, hull, point)) << "hull " << hull;
                }
            }
        }
    }
}

TEST(testmapsQ1, zeroThicknessBrushIsRefusedByName)
{
    // NEW_1036 (ERICW #5). A brush that has no volume is refused where the map is read: one warning that names the
    // brush's line and says why, instead of the winding warnings it produced further on ("invalid winding point",
    // "brush bounds out of range"), and it is written to no hull and not to the -wrbrushes list. A brush with any
    // thickness above the plane tolerance is not refused and stays material.
    auto compile = [](double thickness, const sub002_xform_t &xform, const std::vector<std::string> &extra_args) {
        const auto paths = Sub002Paths("zero_thickness_refused");
        std::ofstream(paths.map) << Sub002MapText(
            {Sub002Box({0, -64, 64}, {thickness, 64, 160})}, sub002_east_t::WALL, xform);
        auto args = extra_args;
        args.push_back("-wrbrushes");
        auto result = LoadTestmap(paths.map, paths.bsp, args);
        std::ifstream log(std::filesystem::path(paths.map).replace_extension(".log"));
        EXPECT_TRUE(log.good()) << "qbsp wrote no log beside the map";
        return std::make_pair(
            std::move(result), std::string((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>()));
    };
    auto count = [](const std::string &log, const std::string &needle) {
        int n = 0;
        for (size_t at = log.find(needle); at != std::string::npos; at = log.find(needle, at + 1)) {
            n++;
        }
        return n;
    };
    const std::vector<std::pair<std::string, sub002_xform_t>> frames{
        {"axial", sub002_xform_t{}}, {"turned", sub002_xform_t{30.0, {40.5, -17.25, 8}}}};
    for (const auto &[frame, xform] : frames) {
        for (const auto &extra_args : sub002_tree_modes) {
            for (const double thickness : {0.0, 0.002, 1.0}) {
                SCOPED_TRACE(fmt::format("{} {} thickness {}", frame, extra_args.back(), thickness));
                const auto [result, log] = compile(thickness, xform, extra_args);
                const auto &[bsp, bspx, prt] = result;
                ASSERT_TRUE(prt.has_value()) << "the room leaked, or no portal file was written";
                const bool refused = thickness == 0.0;

                EXPECT_EQ(refused ? 1 : 0, count(log, "brush refused: it has no volume"));
                if (refused) {
                    // 5 header lines, then the room's six brushes of 8 lines: the seventh brush's first face is line 55
                    EXPECT_NE(std::string::npos, log.find("[line 55]: brush refused: it has no volume"));
                }
                EXPECT_EQ(0, count(log, "invalid winding point"));
                EXPECT_EQ(0, count(log, "brush bounds out of range"));

                const bspxbrushes lump = deserialize<bspxbrushes>(bspx.at("BRUSHLIST"));
                ASSERT_EQ(1, lump.models.size());
                EXPECT_EQ(refused ? 6 : 7, lump.models[0].brushes.size());

                const qvec3d middle = xform.point({thickness / 2, 0, 112});
                for (int hull = 0; hull <= 2; hull++) {
                    EXPECT_EQ(refused ? CONTENTS_EMPTY : CONTENTS_SOLID, Sub002Contents(bsp, hull, middle))
                        << "hull " << hull;
                }
            }
        }
    }
}

TEST(testmapsQ1, sub002CrossingFinsReproducer)
{
    // NEW_990 (ERICW #4): the committed NEW_323F reproducer the issue names, as the compiler's own file rather than a
    // generated one. The column both fins' slabs share is air in the map, above and below the fins.
    const double t = 0.012;
    for (const auto &extra_args : sub002_tree_modes) {
        SCOPED_TRACE(extra_args.back());
        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_brushbsp_sub002_crossing_fins.map", extra_args);
        ASSERT_TRUE(prt.has_value());
        for (const qvec3d &air : Sub002RoomAirGrid()) {
            SCOPED_TRACE(fmt::format("room air {}", air));
            EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, air));
        }
        for (const qvec3d &inside : {qvec3d{t / 2, 40, 112}, qvec3d{40, t / 2, 112}, qvec3d{t / 2, t / 2, 112}}) {
            SCOPED_TRACE(fmt::format("fin material {}", inside));
            EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, inside));
        }
        for (const qvec3d &column : {qvec3d{t / 2, t / 2, 48}, qvec3d{t / 2, t / 2, 176}}) {
            SCOPED_TRACE(fmt::format("column {}", column));
            EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, column));
        }
    }
}

TEST(testmapsQ1, zeroThicknessReproducer)
{
    // NEW_990 (ERICW #5): the committed NEW_323F reproducer the issue names. Releases 1.4513..1.4535 segfaulted on it in
    // hull 1's ChopBrushes (exit 139, no BSP, a stale portal file); now the brush is dropped and the room is right.
    for (const auto &extra_args : sub002_tree_modes) {
        SCOPED_TRACE(extra_args.back());
        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_brushbsp_sub002_zero_thickness.map", extra_args);
        ASSERT_TRUE(prt.has_value()) << "the room leaked, or no portal file was written";
        Sub002ExpectFiniteVertices(bsp);
        for (const qvec3d &air : Sub002RoomAirGrid()) {
            SCOPED_TRACE(fmt::format("room air {}", air));
            EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, air));
        }
        for (const qvec3d &point : {qvec3d{0, 0, 112}, qvec3d{0.01, 0, 112}, qvec3d{-0.01, 30, 100}, qvec3d{8, 0, 112}}) {
            SCOPED_TRACE(fmt::format("point {}", point));
            for (int hull = 0; hull <= 2; hull++) {
                EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, hull, point)) << "hull " << hull;
            }
        }
    }
}

TEST(testmapsQ1, sub002ObliqueSkin)
{
    // a thin brush none of whose broad planes is axial, lying on another solid: a ramp under the
    // plane z - x = 96 (x -96..96, y -64..64) and a skin `t` thick on its slope (x -64..64, y -48..48).
    // It seals nothing. Release 1.4513 at 0.012: 53,568 of the room's 131,072 grid points solid.
    const double s = std::sqrt(0.5);
    for (double t : {0.012, 0.06}) {
        for (const auto &extra_args : sub002_tree_modes) {
            SCOPED_TRACE(fmt::format("thickness {} {}", t, extra_args.back()));
            const sub002_brush_t ramp{
                "bolt9", {{{-1, 0, 1}, 96}, {{0, 0, -1}, 0}, {{1, 0, 0}, 96}, {{0, 1, 0}, 64}, {{0, -1, 0}, 64}}};
            const sub002_brush_t skin{"bolt9", {{{-s, 0, s}, 96 * s + t}, {{s, 0, -s}, -96 * s}, {{1, 0, 0}, 64},
                                                   {{-1, 0, 0}, 64}, {{0, 1, 0}, 48}, {{0, -1, 0}, 48}}};
            const auto [bsp, bspx, prt] = Sub002Compile("oblique_skin", Sub002MapText({ramp, skin}), extra_args);
            const dmodelh2_t *world = &bsp.dmodels[0];
            ASSERT_TRUE(prt.has_value());
            Sub002ExpectFiniteVertices(bsp);

            const double r = t * s; // half the skin's thickness, measured along z
            for (const qvec3d &inside : {qvec3d{-40, 0, 56 + r}, qvec3d{0, -30, 96 + r}, qvec3d{40, 30, 136 + r}}) {
                SCOPED_TRACE(fmt::format("skin material {}", inside));
                EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, inside));
            }
            EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, {0, 0, 48})); // the ramp under it

            // above the skin, and in the skin's own slab past its outline (still above the ramp)
            std::vector<qvec3d> airs{{-40, 0, 57 + 2 * r}, {40, 30, 137 + 2 * r}, {-40, 56, 56 + r}, {-40, -56, 56 + r},
                {-80, 0, 16 + r}, {80, 0, 176 + r}, {-40, 100, 56 + r}, {-150, 0, 20}};
            for (const qvec3d &air : Sub002RoomAirGrid()) {
                if (!(fabs(air[1]) <= 64 && air[0] <= 96 && air[2] - air[0] <= 96)) { // not in the ramp
                    airs.push_back(air);
                }
            }
            for (const qvec3d &air : airs) {
                SCOPED_TRACE(fmt::format("air {}", air));
                EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, air));
            }

            // the skin's top is drawn in its own plane; the ramp beside it in the ramp's
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, {-40, 0, 56 + 2 * r}, {-s, 0, s}));
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, {40, 30, 136 + 2 * r}, {-s, 0, s}));
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, {-40, 56, 56}, {-s, 0, s}));
            EXPECT_TRUE(BSP_FindFacesAtPoint(&bsp, world, {-40, 100, 56 + r}).empty());
        }
    }
}

TEST(testmapsQ1, sub002LiquidFilm)
{
    // a thin brush of WATER: a pool (x -128..0, y -64..64, z 0..48), a bank level with it (x 0..96)
    // and a film of water `t` thick over part of the bank (x 0..64, y -48..48, z 48..48+t). Release
    // 1.4513 at 0.012 keeps the air right and drops the film: the water and its surface must stay.
    for (double t : {0.012, 0.06}) {
        for (const auto &extra_args : sub002_tree_modes) {
            SCOPED_TRACE(fmt::format("thickness {} {}", t, extra_args.back()));
            const auto [bsp, bspx, prt] = Sub002Compile("liquid_film",
                Sub002MapText({Sub002Box({-128, -64, 0}, {0, 64, 48}, "*swater4"), Sub002Box({0, -64, 0}, {96, 64, 48}),
                    Sub002Box({0, -48, 48}, {64, 48, 48 + t}, "*swater4")}),
                extra_args);
            const dmodelh2_t *world = &bsp.dmodels[0];
            ASSERT_TRUE(prt.has_value());
            Sub002ExpectFiniteVertices(bsp);

            for (const qvec3d &water : {qvec3d{32, 0, 48 + t / 2}, qvec3d{8, -40, 48 + t / 2},
                     qvec3d{56, 40, 48 + t / 2}, qvec3d{-64, 0, 24}, qvec3d{-64, 0, 47}}) {
                SCOPED_TRACE(fmt::format("water {}", water));
                EXPECT_EQ(CONTENTS_WATER, Sub002Contents(bsp, 0, water));
            }
            EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, {48, 0, 24})); // the bank

            // the film's own slab past its outline, a unit above everything, and the room
            std::vector<qvec3d> airs{{32, 56, 48 + t / 2}, {32, -56, 48 + t / 2}, {80, 0, 48 + t / 2},
                {-64, 0, 48 + t / 2}, {32, 120, 48 + t / 2}, {32, 0, 49 + t}, {80, 0, 49}, {-64, 0, 49}};
            for (const qvec3d &air : Sub002RoomAirGrid()) {
                if (!(air[0] >= -128 && air[0] <= 96 && fabs(air[1]) <= 64 &&
                        air[2] <= 48)) { // not in the pool or the bank
                    airs.push_back(air);
                }
            }
            for (const qvec3d &air : airs) {
                SCOPED_TRACE(fmt::format("air {}", air));
                EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, air));
            }

            // the surfaces of the film and of the pool are drawn, and the bank beside the film
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, {32, 0, 48 + t}, {0, 0, 1}));
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, {8, -40, 48 + t}, {0, 0, 1}));
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, {-64, 0, 48}, {0, 0, 1}));
            EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, {80, 0, 48}, {0, 0, 1}));
        }
    }
}

TEST(testmapsQ1, sub002OpenWindowStillLeaks)
{
    // the other direction: a compiler that seals by filling is not a repair. The same window with
    // no plate, and with a 0.012 plate that stops 12 units short of the window's edge, must both
    // leak, and neither may be given a portal file.
    const std::pair<const char *, std::vector<sub002_brush_t>> cases[] = {
        {"open_window", {}}, {"short_plate", {Sub002Box({255.988, 112, 144}, {256, 180, 240})}}};
    for (const auto &[name, brushes] : cases) {
        for (const auto &extra_args : sub002_tree_modes) {
            SCOPED_TRACE(fmt::format("{} {}", name, extra_args.back()));
            const auto paths = Sub002Paths(name);
            std::ofstream(paths.map) << Sub002MapText(brushes, sub002_east_t::WINDOW);
            auto compile = [&]() { LoadTestmap(paths.map, paths.bsp, extra_args); };
            EXPECT_THAT(compile,
                testing::ThrowsMessage<std::exception>(testing::HasSubstr("Aborting because -leaktest was used.")));
            EXPECT_FALSE(std::filesystem::exists(paths.prt));
            EXPECT_TRUE(std::filesystem::exists(paths.pts));
        }
    }
}

TEST(testmapsQ1, leaktest)
{
    auto l = []() {
        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_cube.map", {"-leaktest"});
    };

    EXPECT_THAT(
            l, testing::ThrowsMessage<std::exception>(testing::HasSubstr("Aborting because -leaktest was used.")));
}
/* As FaceOnPlaneAtPoint in test_qbsp_q2.cc: a face at `point` that wears `normal` itself, not a neighbouring facet. */
static const mface_t *Q1FaceOnPlaneAtPoint(const mbsp_t &bsp, const qvec3d &point, const qvec3d &normal)
{
    for (const mface_t *face : BSP_FindFacesAtPoint(&bsp, &bsp.dmodels[0], point, normal)) {
        if (qv::dot(Face_Normal(&bsp, face), normal) > 0.9999) {
            return face;
        }
    }
    return nullptr;
}

/* Compile a Quake 1 test map as LoadTestmap does, without its CheckBsp, for a map whose integrity failure is counted. */
static mbsp_t CompileTestmapQ1WithoutCheckBsp(const std::filesystem::path &name, std::vector<std::string> extra_args)
{
    const auto map_path = std::filesystem::path(testmaps_dir) / name;
    auto bsp_path = map_path;
    bsp_path.replace_extension(".bsp");

    std::vector<std::string> args{"", "-noverbose"};
    args.insert(args.end(), extra_args.begin(), extra_args.end());
    args.push_back(map_path.string());
    args.push_back(bsp_path.string());

    InitQBSP(args);
    ProcessFile();

    bspdata_t bspdata;
    LoadBSPFile(bsp_path, &bspdata);
    ConvertBSPFormat(&bspdata, &bspver_generic);
    return std::move(std::get<mbsp_t>(bspdata.bsp));
}

TEST(testmapsQ1, sculptTinyNodePortalDrawn)
{
    // NEW_328: testmapsQ2.sculptTinyNodePortalDrawn's geometry compiled as Quake 1 (the same planes, the Quake II face
    // tails dropped). The hull-0 tree has the same 0.135-wide cap strip with a tiny node portal, and Quake 1 drew it no
    // more than -q2bsp did. It must be drawn; air in front, solid behind, in hull 0.
    const std::pair<qvec3d, qvec3d> strips[] = {
        {{-25.078720405533833, 56.56854299524737, 288.09104809166075},
            {0.008456893727033727, 0.020883349761996524, 0.9997461511059733}}};
    auto check = [&](const mbsp_t &bsp) {
        const dmodelh2_t *world = &bsp.dmodels[0];
        for (const auto &[point, normal] : strips) {
            SCOPED_TRACE(fmt::format("point {}", point));
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 0, world, point + normal * 0.25));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 0, world, point - normal * 0.25));
            EXPECT_NE(nullptr, Q1FaceOnPlaneAtPoint(bsp, point, normal));
        }
    };
    // as there, CheckBsp's question is audited apart and bounded; in Quake 1, before / after the draw-only portals,
    // -tjunc mwt 44 / 45 reversed or flat slivers (the one more: the same spike on the same kept triangle) and 85 / 86
    // three-point readings, -tjunc none 0 / 0 and 5 / 5. Those counts are the sliver pass's float arithmetic and differ by
    // platform (release run 39391773523 of a94299e4: macOS arm64 48 / 92, macOS x86-64 at most 86 / 87, Windows 91
    // three-point), so the bound is the most any built target measured; the strip assertions above hold on all of them
    for (const auto &[tjunc, reversed_at_most, three_point_at_most] :
        {std::tuple<const char *, size_t, size_t>{"mwt", 48, 92}, std::tuple<const char *, size_t, size_t>{"none", 0, 5}}) {
        SCOPED_TRACE(fmt::format("-tjunc {}", tjunc));
        const auto prt_path = std::filesystem::path(testmaps_dir) / "q1_sculpt_tiny_node_portal.prt";
        std::filesystem::remove(prt_path);
        const mbsp_t bsp = CompileTestmapQ1WithoutCheckBsp("q1_sculpt_tiny_node_portal.map", {"-tjunc", tjunc});
        EXPECT_TRUE(std::filesystem::exists(prt_path)) << "no portal file: the map leaked";
        check(bsp);
        const winding_audit_t audit = AuditFaceWindings(bsp, 0.5);
        EXPECT_LE(audit.reversed, reversed_at_most);
        EXPECT_LE(audit.three_point, three_point_at_most);
        testing::Test::RecordProperty(fmt::format("tjunc_{}_reversed", tjunc), static_cast<int>(audit.reversed));
        testing::Test::RecordProperty(fmt::format("tjunc_{}_three_point", tjunc), static_cast<int>(audit.three_point));
    }
}

TEST(testmapsQ1, hairlineCrackOpenPocketFilled)
{
    // NEW_328 control for sculptTinyNodePortalDrawn, revised by NEW_328A. A closed pocket under the floor is joined to
    // the room only by a 0.15-wide crack, so every portal into the crack is tiny. The flood that decides what is outside
    // does not cross those portals, so the room does not leak through the crack, and nothing is reached through it.
    // Until NEW_328A the crack was filled with the pocket. The crack is air in the map, thinner than the tiny limit, and
    // opens to the room through draw-only portals only; FillOutside now keeps such a dead-end leaf open (and only it --
    // never what lies beyond it), so the crack is air with its walls drawn, and the pocket is still filled (README:
    // Known limits). No face is drawn inside the pocket, and the floor round the crack is drawn.
    for (const std::vector<std::string> &extra_args :
        {std::vector<std::string>{"-leaktest"}, std::vector<std::string>{"-leaktest", "-forcegoodtree"}}) {
        SCOPED_TRACE(extra_args.back());
        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_hairline_crack_pocket.map", extra_args);
        const dmodelh2_t *world = &bsp.dmodels[0];
        ASSERT_TRUE(prt.has_value());

        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 0, world, {-100, -100, 40}));
        for (const qvec3d &filled : {qvec3d{32, 0, -32}, qvec3d{-32, 0, -32}}) {
            SCOPED_TRACE(fmt::format("pocket {}", filled));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 0, world, filled));
        }
        for (const qvec3d &air : {qvec3d{0.075, 0, -8}, qvec3d{0.075, 0, -0.5}}) {
            SCOPED_TRACE(fmt::format("crack {}", air));
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 0, world, air));
        }
        EXPECT_NE(nullptr, Q1FaceOnPlaneAtPoint(bsp, {0, 0, -8}, {1, 0, 0})) << "the crack's west wall";
        EXPECT_NE(nullptr, Q1FaceOnPlaneAtPoint(bsp, {0.15, 0, -8}, {-1, 0, 0})) << "the crack's east wall";
        for (const mface_t &face : bsp.dfaces) {
            for (const auto &v : Face_Points(&bsp, &face)) {
                EXPECT_GT(v[2], -16.01) << "a face below the crack, in the pocket";
            }
        }
        EXPECT_NE(nullptr, Q1FaceOnPlaneAtPoint(bsp, {-32, 0, 0}, {0, 0, 1}));
        EXPECT_NE(nullptr, Q1FaceOnPlaneAtPoint(bsp, {32, 0, 0}, {0, 0, 1}));
    }
}

/* NEW_328A: as testmapsQ2.sliverOwnerDrawn's (test_qbsp_q2.cc), on the Quake 1 adapter of the same heightfield */
static const qvec3d q1_sliver_owner_normal{0.005533653616743923, 0.0058591430458163766, 0.999967524032865};
static const qvec3d q1_sliver_owner_points[] = {{52.7, 57.4, 8.05465525}, {53.4, 58.8, 8.0425785}};

static void CheckSliverOwnerPoint(const mbsp_t &bsp, const qvec3d &point, const qvec3d &normal, const char *texture)
{
    SCOPED_TRACE(fmt::format("point {}", point));
    const dmodelh2_t *world = &bsp.dmodels[0];
    EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 0, world, point + normal * 0.25));
    EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 0, world, point - normal * 0.25));
    const mface_t *face = FaceDrawingPoint(bsp, point, normal);
    ASSERT_NE(nullptr, face);
    EXPECT_STREQ(texture, Face_TextureName(&bsp, face));
}

TEST(testmapsQ1, sliverOwnerDrawn)
{
    // NEW_328A. testmapsQ2.sliverOwnerDrawn's heightfield compiled as Quake 1 (the same planes): release 1.4530 drew both
    // points on another brush's plane, 0.034 and 0.055 away, in both tree modes (AUT surface matrix smx.q1.s09.rock.res16 S1/S2,
    // the same class). Each must be drawn on its own facet's plane, with its texture and the classic texel mapping
    // ("0 0 0 1 1" on a nearly +Z facet: s = x, t = -y), air in front and the facet's brush behind.
    for (const std::vector<std::string> &extra_args : {std::vector<std::string>{}, std::vector<std::string>{"-forcegoodtree"}}) {
        SCOPED_TRACE(extra_args.empty() ? "default tree" : extra_args.back());
        const auto prt_path = std::filesystem::path(testmaps_dir) / "q1_sliver_owner_heightfield.prt";
        std::filesystem::remove(prt_path);
        const mbsp_t bsp = CompileTestmapQ1WithoutCheckBsp("q1_sliver_owner_heightfield.map", extra_args);
        EXPECT_TRUE(std::filesystem::exists(prt_path)) << "no portal file: the map leaked";
        for (const qvec3d &point : q1_sliver_owner_points) {
            CheckSliverOwnerPoint(bsp, point, q1_sliver_owner_normal, "bolt9");
            if (const mface_t *face = FaceDrawingPoint(bsp, point, q1_sliver_owner_normal)) {
                const qvec2f st = Face_WorldToTexCoord(&bsp, face, point);
                EXPECT_NEAR(point[0], st[0], 0.01);
                EXPECT_NEAR(-point[1], st[1], 0.01);
            }
        }
    }
}

TEST(testmapsQ1, sliverOwnerPerturbed)
{
    // NEW_328A: the same heightfield moved by representable amounts, turned 15 and 45 degrees about the room's middle,
    // and with the facet's own vertex (54, 54) raised and lowered by 1/1024 either side of the decision. The literal
    // expectation is the source's: the two points, carried by the same transform, are drawn on their own facet. None of
    // these is required to have failed before; they are where the original failure sits.
    const std::string original = [] {
        std::ifstream in(std::filesystem::path(testmaps_dir) / "q1_sliver_owner_heightfield.map");
        return std::string(std::istreambuf_iterator<char>(in), {});
    }();
    const qvec3d middle{48, 48, 0};
    auto turn = [&](double degrees) {
        const double a = degrees * Q_PI / 180.0, c = std::cos(a), s = std::sin(a);
        return [=](const qvec3d &p) {
            const qvec3d d = p - middle;
            return middle + qvec3d{c * d[0] - s * d[1], s * d[0] + c * d[1], d[2]};
        };
    };
    auto lift = [](double dz) {
        return [=](const qvec3d &p) {
            // the heightfield's vertex (54, 54) on the facets' plane points only, not the prisms' vertical sides
            return (std::fabs(p[0] - 54) < 1e-9 && std::fabs(p[1] - 54) < 1e-9 && p[2] > 1 && p[2] < 32) ? p + qvec3d{0, 0, dz} : p;
        };
    };
    const std::vector<std::pair<std::string, std::function<qvec3d(const qvec3d &)>>> cases{
        {"exact", [](const qvec3d &p) { return p; }},
        {"moved", [](const qvec3d &p) { return p + qvec3d{0.125, -0.375, 0.25}; }},
        {"turned 15", turn(15)},
        {"turned 45", turn(45)},
        {"vertex up 1/1024", lift(1.0 / 1024)},
        {"vertex down 1/1024", lift(-1.0 / 1024)},
    };
    const auto dir = std::filesystem::temp_directory_path() / "ericw-tools-tests-new328a";
    std::filesystem::create_directories(dir);
    for (const auto &[name, transform] : cases) {
        SCOPED_TRACE(name);
        const auto map_path = dir / "sliver_owner.map";
        std::ofstream(map_path) << TransformMapPoints(original, transform);
        auto prt_path = map_path;
        prt_path.replace_extension(".prt");
        std::filesystem::remove(prt_path);
        // an absolute path: CompileTestmapQ1WithoutCheckBsp's testmaps_dir / path is the path itself
        const mbsp_t bsp = CompileTestmapQ1WithoutCheckBsp(map_path, {"-forcegoodtree", "-wadpath", std::string(testmaps_dir)});
        ASSERT_TRUE(std::filesystem::exists(prt_path)) << "the map leaked";
        const qvec3d n = qv::normalize(transform(q1_sliver_owner_normal + middle) - transform(middle));
        for (const qvec3d &point : q1_sliver_owner_points) {
            CheckSliverOwnerPoint(bsp, transform(point), n, "bolt9");
        }
    }
}

TEST(testmapsQ1, pipeThinWedgeDrawn)
{
    // NEW_328A. AUT's PIPES P04 large pull (pmx.q1.p04.pull.5d.ny S1), cropped: the bore's 0.3-tall ring strips at
    // z -48..-47.7 are recessed up to 0.019 behind their neighbours' tilted faces. Splitting those faces' big portals by
    // the strip's plane leaves the strip-side piece tiny (0.15 wide), and SplitNodePortals folds the whole portal onto
    // the solid side: the 0.019-deep wedge of air in front of the strip had no portal to the bore at all, the outside
    // fill filled it, and the strip was never drawn (release 1.4530: these 9 points; the uncropped map: 5 of its 6).
    // The wedge is air: it must be open, the strip drawn on its own plane, the bore round it open and the tilted faces
    // above and below it still drawn.
    const qvec3d strip{-0.3090170274757335, 0.9510565055400555, 0};
    const qvec3d points[] = {{-42.800679, -64.001865, -47.85}, {-44.62044135, -64.5931417, -47.9025},
        {-46.4402037, -65.1844184, -47.955}, {-44.62044135, -64.5931417, -47.7975},
        {-46.4402037, -65.1844184, -47.745}, {-40.98091665, -63.4105883, -47.7975},
        {-39.1611543, -62.8193116, -47.745}, {-40.98091665, -63.4105883, -47.9025}, {-39.1611543, -62.8193116, -47.955}};
    // the strip's neighbours: the tilted face below (z < -48) and above (z > -47.7), each at the point of its own plane
    // nearest the third point's line, 0.2 past the strip's edge
    const std::pair<qvec3d, qvec3d> neighbours[] = {
        {{-46.432585, -65.207866, -48.196913}, {-0.3066228041836681, 0.9436880548771767, -0.12423892721959068}},
        {{-46.432223, -65.208981, -47.503393}, {-0.30638479431919663, 0.9429554036181137, 0.13024386587238593}}};
    for (const std::vector<std::string> &extra_args : {std::vector<std::string>{}, std::vector<std::string>{"-forcegoodtree"}}) {
        SCOPED_TRACE(extra_args.empty() ? "default tree" : extra_args.back());
        const auto prt_path = std::filesystem::path(testmaps_dir) / "q1_pipe_thin_wedge.prt";
        std::filesystem::remove(prt_path);
        const mbsp_t bsp = CompileTestmapQ1WithoutCheckBsp("q1_pipe_thin_wedge.map", extra_args);
        EXPECT_TRUE(std::filesystem::exists(prt_path)) << "no portal file: the map leaked";
        const dmodelh2_t *world = &bsp.dmodels[0];
        for (const qvec3d &point : points) {
            SCOPED_TRACE(fmt::format("point {}", point));
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 0, world, point + strip * 0.003)) << "the wedge";
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 0, world, point + strip * 0.25)) << "the bore";
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 0, world, point - strip * 0.1));
            const mface_t *face = FaceDrawingPoint(bsp, point, strip);
            ASSERT_NE(nullptr, face);
            EXPECT_STREQ("bolt9", Face_TextureName(&bsp, face));
        }
        for (const auto &[point, normal] : neighbours) {
            SCOPED_TRACE(fmt::format("neighbour {}", point));
            EXPECT_NE(nullptr, FaceDrawingPoint(bsp, point, normal));
        }
    }
}

TEST(testmapsQ1, foldedNeedleDoesNotJoinLeaves)
{
    // NEW_377. SplitNodePortals folds a tiny piece of a portal into the other child, uncut, and WindingIsTiny counts edges,
    // so a needle 271 units long and 0.12 wide at its base is "tiny". That child then held a portal reaching 271 units
    // past its own volume, and a piece of it split off later joined a leaf of the corridor to a leaf behind its wall. The
    // map is sealed in hull 0, and through releases 1.4535 and 1.4536 hull 1's outside fill walked across that portal.
    // -forcegoodtree only: the map was reduced under it, the mode every Companion build uses. The reduction kept what that
    // tree needs and nothing else, so the same 310 brushes leak in hull 0 under the default tree, fixed or not (the map they
    // came from is sealed in all three hulls under both).
    const auto map_path = std::filesystem::path(testmaps_dir) / "q1_folded_needle_corridor.map";
    auto prt_path = map_path;
    prt_path.replace_extension(".prt");
    std::filesystem::remove(prt_path);
    const mbsp_t bsp = CompileTestmapQ1WithoutCheckBsp("q1_folded_needle_corridor.map", {"-leaktest", "-forcegoodtree"});
    EXPECT_TRUE(std::filesystem::exists(prt_path)) << "no portal file: the map leaked";
    for (int hull : {0, 1, 2}) {
        SCOPED_TRACE(fmt::format("hull {}", hull));
        // the corridor, and the player's own point
        EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, hull, {-300, 2400, 92}));
        // the wall the route crossed, 8.6 units inside a BEND piece
        EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, hull, {-271.623609426, 2589.590605463, 72.589816194}));
    }

    // the other direction: the same map with the west plug taken out has a real opening, and hull 0 must still report it.
    const auto open_paths = Sub002Paths("folded_needle_open");
    {
        std::ifstream in(map_path);
        std::string map_text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const size_t plug = map_text.find("// the west plug");
        ASSERT_NE(std::string::npos, plug);
        const size_t end = map_text.find("}", plug);
        ASSERT_NE(std::string::npos, end);
        map_text.erase(plug, end + 1 - plug);
        std::ofstream(open_paths.map) << map_text;
    }
    auto compile = [&]() { LoadTestmap(open_paths.map, open_paths.bsp, {"-leaktest", "-forcegoodtree"}); };
    EXPECT_THAT(compile, testing::ThrowsMessage<std::exception>(testing::HasSubstr("Aborting because -leaktest was used.")));
    EXPECT_FALSE(std::filesystem::exists(open_paths.prt));
    EXPECT_TRUE(std::filesystem::exists(open_paths.pts));
}

TEST(testmapsQ1, foldedNeedleAuthoredCorridors)
{
    // NEW_377, the same defect as foldedNeedleDoesNotJoinLeaves in corridors made only by the product's kernel: release 1.4536
    // reads each as a leak in the hull named, with hull 0 sealed. Expanding brushes cannot open a map hull 0 sealed.
    for (const char *name : {"q1_folded_needle_bend_hull2.map", "q1_folded_needle_rotated_hull1.map"}) {
        SCOPED_TRACE(name);
        auto prt_path = std::filesystem::path(testmaps_dir) / name;
        prt_path.replace_extension(".prt");
        std::filesystem::remove(prt_path);
        CompileTestmapQ1WithoutCheckBsp(name, {"-leaktest", "-forcegoodtree"});
        EXPECT_TRUE(std::filesystem::exists(prt_path)) << "no portal file: the map leaked";
    }
}

TEST(testmapsQ1, brushPastWorldExtent)
{
    // NEW_377. A side whose winding reaches past the world extent is dropped with a warning. CreateBrushWindings reset the
    // winding inside the loop walking it and then moved from the empty optional, so the side kept freed points and qbsp
    // crashed later, in SplitBrush's allocator: every run on this corridor through release 1.4543. It must compile sealed,
    // with the player's point open in every hull. Windings use TBB's allocator, so AddressSanitizer cannot see this.
    auto prt_path = std::filesystem::path(testmaps_dir) / "q1_brush_past_world_extent.prt";
    std::filesystem::remove(prt_path);
    const mbsp_t bsp = CompileTestmapQ1WithoutCheckBsp("q1_brush_past_world_extent.map", {"-leaktest", "-forcegoodtree"});
    EXPECT_TRUE(std::filesystem::exists(prt_path)) << "no portal file: the map leaked";
    ASSERT_FALSE(bsp.dclipnodes.empty());
    for (int hull : {0, 1, 2}) {
        SCOPED_TRACE(fmt::format("hull {}", hull));
        EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, hull, {-207, -72, 86}));
    }
}

TEST(testmapsQ1, clipHullInsideOneBrushIsOneLeaf)
{
    // NEW_329: in a collision hull every brush is plain SOLID, so BuildTree_r makes a node that lies wholly inside one
    // of them a leaf instead of splitting it on, which it did until the hull of a thin-walled pipe was millions of SOLID
    // leaves PruneNodes folded back into one. A hollow 16-sided tube of 192 thin wall pieces (the Auto-Pigeon PIPES
    // cell): before, qbsp ran past 300 s and 4.4 GB building its hulls and was killed (the fork at a94299e4,
    // -forcegoodtree); after, 12 s and 0.27 GB. Read off qbsp's own -loghulls statistics, not a clock (a loaded host took 590 s with the rule in place): the rule fires in hulls 1 and 2, and hull 1's first tree holds 131,660 leaves
    // where it held millions (bound 300,000). The collision it builds is the geometry's: the bore is open in hull 0 and
    // closed in hulls 1 and 2 (narrower than either player box), the walls are solid in every hull, and the room round
    // the tube is open in every hull.
    // the log mask is process-wide and settings only ever clear STAT from it (an earlier test's -noverbose did), so it
    // is put back for this compile, -nostat 0 keeps this compile's -noverbose from clearing it, and it is restored after
    const auto mask = logging::mask;
    logging::mask |= logging::flag::STAT;
    const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_clip_hull_hollow_tube.map", {"-forcegoodtree", "-loghulls", "-nostat", "0"});
    logging::mask = mask;
    {
        std::ifstream log(std::filesystem::path(testmaps_dir) / "q1_clip_hull_hollow_tube.log");
        ASSERT_TRUE(log.good()) << "qbsp wrote no log beside the map";
        const auto number = [](const std::string &line) {
            std::string digits;
            for (char c : line) {
                if (std::isdigit(static_cast<unsigned char>(c))) {
                    digits += c;
                } else if (c != ',' && !digits.empty()) {
                    break;
                }
            }
            return digits.empty() ? size_t{0} : static_cast<size_t>(std::stoull(digits));
        };
        int hull = -1;
        std::map<int, size_t> inside_one_brush, first_tree_leaves;
        for (std::string line; std::getline(log, line);) {
            if (line.rfind("Processing hull ", 0) == 0) {
                hull = line[16] - '0';
            } else if (line.find("collision-hull nodes inside one solid brush") != std::string::npos) {
                inside_one_brush[hull] += number(line);
            } else if (line.find("leafs total") != std::string::npos && !first_tree_leaves.count(hull)) {
                first_tree_leaves[hull] = number(line);
            }
        }
        for (const int h : {1, 2}) {
            SCOPED_TRACE(fmt::format("hull {}", h));
            EXPECT_GT(inside_one_brush[h], 0u) << "no node inside one solid brush was made a leaf";
            testing::Test::RecordProperty(fmt::format("hull{}_first_tree_leaves", h), static_cast<int>(first_tree_leaves[h]));
        }
        EXPECT_GT(first_tree_leaves[1], 0u) << "no hull 1 leaf count in the log";
        EXPECT_LT(first_tree_leaves[1], 300000u) << "hull 1 is split inside solid again";
    }
    ASSERT_TRUE(prt.has_value()) << "no portal file: the room leaked";

    const dmodelh2_t *world = &bsp.dmodels[0];
    const qvec3d axis = qv::normalize(qvec3d{0.83, 0.41, 0.37});
    const qvec3d across = qv::normalize(qvec3d{-axis[1], axis[0], 0});
    const auto at = [&](double along, double out) { return axis * along + across * out; };
    for (const double along : {0.0, 20.0}) {
        SCOPED_TRACE(fmt::format("bore at {}", along));
        EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 0, world, at(along, 0)));
        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 1, world, at(along, 0)));
        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 2, world, at(along, 0)));
    }
    for (const qvec3d &wall : {at(0, 14.5), at(-24, 14.5)}) {
        SCOPED_TRACE(fmt::format("wall {}", wall));
        for (int hull = 0; hull <= 2; ++hull) {
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, hull, world, wall));
        }
    }
    for (const qvec3d &air : {at(0, 100), at(30, 100), at(0, -100)}) {
        SCOPED_TRACE(fmt::format("room {}", air));
        for (int hull = 0; hull <= 2; ++hull) {
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, hull, world, air));
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Two nearly coincident split planes (NEW_390). A node already split by plane A is split again by
// plane B, 0.0004 from A and 1.5e-5 rad off it: the faces of two neighbouring bricks that should
// have been one surface. Every brush that A cut ends on A, within PLANESIDE_EPSILON of B, so SplitBrush
// kept each whole on the far side of B and the wedge between A and B got none of them: one EMPTY leaf
// through solid, too thin to be carved again, through which the outside flood leaked. Found on an
// Auto-Pigeon re-bent corridor (NEW_381 seed 1017: a film through a brush 6 units thick). This scene
// is generated from the numbers below and nothing else: a closed room under a general rotation, with
// bricks whose top faces lie alternately on A and B, and A running down through the floor into the void.
// Every expectation is read off those half-spaces, never off what a compiler wrote.
// ---------------------------------------------------------------------------------------------

struct film_params_t
{
    double yaw = 62.09, pitch = -6.64, roll = 17.78; // degrees: the whole scene is turned so that no plane is axial
    double slope = 30.29; // degrees: the slope of plane A in the scene's own frame
    double tilt = 1.5e-5; // radians between A and B
    double gap = 0.000376; // how far B lies from A where A crosses the floor's middle
    int bricks = 4;
    double brick_w = 9.27, bottom = -0.823, lead = 8.73, run = 99.52;
    double floor = 1.859; // floor thickness (the other walls are 16)
    qvec3d offset{0, 0, 0};
    bool mirror = false;
    bool open_floor = false; // a real hole through the floor where A crosses it: the room must leak
    std::vector<std::vector<qplane3d>> extra; // more brushes, in the scene's frame
};

struct film_scene_t
{
    std::vector<std::vector<qplane3d>> brushes; // in the scene's own frame; inside is dot(n, p) <= d
    qplane3d a, b;
    double foot = -40;
    double roomhalf = 128, roomtop = 128;
};

static std::vector<qplane3d> FilmBox(const qvec3d &lo, const qvec3d &hi)
{
    return {{{1, 0, 0}, hi[0]}, {{-1, 0, 0}, -lo[0]}, {{0, 1, 0}, hi[1]}, {{0, -1, 0}, -lo[1]}, {{0, 0, 1}, hi[2]},
        {{0, 0, -1}, -lo[2]}};
}

static film_scene_t FilmScene(const film_params_t &p)
{
    film_scene_t s;
    const double F = p.floor;
    if (p.open_floor) {
        s.brushes.push_back(FilmBox({-144, -144, -F}, {s.foot - 30, 144, 0}));
        s.brushes.push_back(FilmBox({s.foot + 30, -144, -F}, {144, 144, 0}));
        s.brushes.push_back(FilmBox({s.foot - 30, -144, -F}, {s.foot + 30, -60, 0}));
        s.brushes.push_back(FilmBox({s.foot - 30, 60, -F}, {s.foot + 30, 144, 0}));
    } else {
        s.brushes.push_back(FilmBox({-144, -144, -F}, {144, 144, 0}));
    }
    s.brushes.push_back(FilmBox({-144, -144, 128}, {144, 144, 144}));
    s.brushes.push_back(FilmBox({-144, -144, -F}, {-128, 144, 144}));
    s.brushes.push_back(FilmBox({-144, -144, -F}, {144, -128, 144}));
    s.brushes.push_back(FilmBox({-144, 128, -F}, {144, 144, 144}));
    s.brushes.push_back(FilmBox({128, -144, -F}, {144, 144, 144}));

    const double slope = p.slope * Q_PI / 180.0;
    const qvec3d na = qv::normalize(qvec3d{-tan(slope), 0, 1});
    const qvec3d pa{s.foot, 0, -F / 2};
    s.a = {na, qv::dot(na, pa)};
    const qvec3d nb = qv::normalize(qvec3d{-tan(slope + p.tilt), 0, 1});
    s.b = {nb, qv::dot(nb, pa + na * p.gap)};
    double y = -p.bricks * p.brick_w / 2;
    for (int i = 0; i < p.bricks; i++) {
        const qplane3d &top = (i % 2 == 0) ? s.a : s.b;
        s.brushes.push_back({top, {{1, 0, 0}, s.foot + p.run}, {{-1, 0, 0}, -(s.foot - p.lead)},
            {{0, 1, 0}, y + p.brick_w}, {{0, -1, 0}, -y}, {{0, 0, -1}, -p.bottom}});
        y += p.brick_w;
    }
    for (const auto &brush : p.extra) {
        s.brushes.push_back(brush);
    }
    return s;
}

// the player start, in the scene's frame: clear of the floor, the ceiling and the bricks in all three hulls
static const qvec3d film_start{-60, -60, 45};

// the scene's frame to the map's: mirror y (if asked), turn, move
struct film_xform_t
{
    double m[3][3];
    bool mirror;
    qvec3d offset;

    explicit film_xform_t(const film_params_t &p) : mirror(p.mirror), offset(p.offset)
    {
        const double y = p.yaw * Q_PI / 180, pi = p.pitch * Q_PI / 180, r = p.roll * Q_PI / 180;
        const double rz[3][3] = {{cos(y), -sin(y), 0}, {sin(y), cos(y), 0}, {0, 0, 1}};
        const double ry[3][3] = {{cos(pi), 0, sin(pi)}, {0, 1, 0}, {-sin(pi), 0, cos(pi)}};
        const double rx[3][3] = {{1, 0, 0}, {0, cos(r), -sin(r)}, {0, sin(r), cos(r)}};
        double t[3][3];
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) {
                t[i][j] = 0;
                for (int k = 0; k < 3; k++)
                    t[i][j] += ry[i][k] * rx[k][j];
            }
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) {
                m[i][j] = 0;
                for (int k = 0; k < 3; k++)
                    m[i][j] += rz[i][k] * t[k][j];
            }
    }
    qvec3d vector(qvec3d v) const
    {
        if (mirror) {
            v[1] = -v[1];
        }
        return {m[0][0] * v[0] + m[0][1] * v[1] + m[0][2] * v[2], m[1][0] * v[0] + m[1][1] * v[1] + m[1][2] * v[2],
            m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2]};
    }
    qvec3d point(const qvec3d &p) const { return vector(p) + offset; }
};

static std::string FilmMapText(const film_params_t &p, const std::string &wad)
{
    const film_scene_t s = FilmScene(p);
    const film_xform_t x(p);
    std::string text = fmt::format("// Game: Quake\n// Format: Standard\n{{\n\"classname\" \"worldspawn\"\n\"wad\" \"{}\"\n", wad);
    for (const auto &brush : s.brushes) {
        text += "{\n";
        for (const auto &plane : brush) {
            const qvec3d n = qv::normalize(plane.normal);
            const qvec3d o = n * plane.dist;
            const qvec3d a = fabs(n[2]) < 0.9 ? qvec3d{0, 0, 1} : qvec3d{1, 0, 0};
            const qvec3d u = qv::normalize(qv::cross(n, a));
            const qvec3d v = qv::cross(n, u);
            // (p0 - p1) x (p2 - p1) is the outward normal; a mirror reverses it, so the points are swapped
            qvec3d p0 = x.point(o + u * 64.0), p1 = x.point(o), p2 = x.point(o + v * 64.0);
            if (p.mirror) {
                std::swap(p0, p2);
            }
            text += fmt::format(
                "( {:.10f} {:.10f} {:.10f} ) ( {:.10f} {:.10f} {:.10f} ) ( {:.10f} {:.10f} {:.10f} ) bolt9 0 0 0 1 1\n",
                p0[0], p0[1], p0[2], p1[0], p1[1], p1[2], p2[0], p2[1], p2[2]);
        }
        text += "}\n";
    }
    const qvec3d start = x.point(film_start);
    text += fmt::format(
        "}}\n{{\n\"classname\" \"info_player_start\"\n\"origin\" \"{:.4f} {:.4f} {:.4f}\"\n}}\n", start[0], start[1], start[2]);
    return text;
}

// how far inside the deepest source brush a point of the scene's frame is (negative: outside every brush by that much)
static double FilmSourceDepth(const film_scene_t &s, const qvec3d &q)
{
    double best = -std::numeric_limits<double>::infinity();
    for (const auto &brush : s.brushes) {
        double depth = std::numeric_limits<double>::infinity();
        for (const auto &plane : brush) {
            depth = std::min(depth, plane.dist - qv::dot(plane.normal, q));
        }
        best = std::max(best, depth);
    }
    return best;
}

// points strictly between A and B (the wedge a split by both leaves), at heights through the floor and up into the room
static std::vector<qvec3d> FilmGapPoints(const film_scene_t &s, const film_params_t &p)
{
    std::vector<qvec3d> points;
    const double slope = tan(p.slope * Q_PI / 180.0);
    for (double z : {-p.floor * 0.9, -p.floor * 0.7, -p.floor * 0.5, -p.floor * 0.3, -p.floor * 0.1, 0.5, 3.0, 12.0, 30.0}) {
        for (double y = -120; y <= 120; y += 7.5) {
            const qvec3d on_a{s.foot + (z + p.floor / 2) / slope, y, z};
            const double gap = (s.b.dist - qv::dot(s.b.normal, on_a)) / qv::dot(s.b.normal, s.a.normal);
            if (fabs(gap) < 2e-5) {
                continue; // A and B cross here: no wedge to sample
            }
            points.push_back(on_a + s.a.normal * (gap * 0.5));
        }
    }
    return points;
}

static void FilmCheck(const film_params_t &p, const mbsp_t &bsp, const std::optional<prtfile_t> &prt)
{
    const film_scene_t s = FilmScene(p);
    const film_xform_t x(p);
    const dmodelh2_t *world = &bsp.dmodels[0];

    // sealed: -leaktest did not throw, and the portal file is this compile's own
    ASSERT_TRUE(prt.has_value());
    EXPECT_FALSE(prt->portals.empty());
    ASSERT_FALSE(bsp.dclipnodes.empty());
    for (int hullnum = 0; hullnum < 3; hullnum++) {
        EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, hullnum, x.point(film_start))) << "hull " << hullnum;
    }

    // the wedge between A and B: material where the source has a brush, air where it has none
    int air = 0, floor_material = 0;
    for (const qvec3d &q : FilmGapPoints(s, p)) {
        const double depth = FilmSourceDepth(s, q);
        const bool in_room = fabs(q[0]) < s.roomhalf - 0.05 && fabs(q[1]) < s.roomhalf - 0.05 && q[2] > 0.05 &&
                             q[2] < s.roomtop - 0.05;
        SCOPED_TRACE(fmt::format("gap point {} (scene frame), source depth {}", q, depth));
        if (depth >= 0.05) {
            floor_material += q[2] < 0;
            EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, x.point(q))) << "source material reads empty";
        } else if (depth <= -0.05 && in_room) {
            air++;
            EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, x.point(q))) << "source air reads solid";
        }
    }
    EXPECT_GE(floor_material, 40); // the samples did reach the floor's solid
    EXPECT_GE(air, 40); // and the room's air

    // a coarse lattice of the room: its air is air and its bricks are solid
    for (double gx = -120; gx <= 120; gx += 20) {
        for (double gy = -120; gy <= 120; gy += 20) {
            for (double gz : {0.25, 2.0, 10.0, 40.0, 120.0}) {
                const qvec3d q{gx, gy, gz};
                const double depth = FilmSourceDepth(s, q);
                if (fabs(depth) < 0.05) {
                    continue;
                }
                SCOPED_TRACE(fmt::format("room point {} (scene frame), source depth {}", q, depth));
                EXPECT_EQ(depth > 0 ? CONTENTS_SOLID : CONTENTS_EMPTY, Sub002Contents(bsp, 0, x.point(q)));
            }
        }
    }

    // drawn where the source puts surfaces: the floor beside the bricks, and an A brick's and a B brick's top
    const double slope = tan(p.slope * Q_PI / 180.0);
    const double y0 = -p.bricks * p.brick_w / 2;
    const double xt = s.foot + 40;
    const std::pair<qvec3d, qvec3d> faces[] = {{{80, 80, 0}, {0, 0, 1}},
        {{xt, y0 + p.brick_w / 2, slope * 40 - p.floor / 2}, s.a.normal},
        {{xt, y0 + p.brick_w * 1.5, (s.b.dist - s.b.normal[0] * xt) / s.b.normal[2]}, s.b.normal}};
    for (const auto &[foot, normal] : faces) {
        SCOPED_TRACE(fmt::format("face at {} (scene frame)", foot));
        EXPECT_NE(nullptr, BSP_FindFaceAtPoint(&bsp, world, x.point(foot), x.vector(normal)));
    }
}

static std::tuple<mbsp_t, bspxentries_t, std::optional<prtfile_t>> FilmCompile(
    const std::string &name, const film_params_t &p, const std::vector<std::string> &extra_args)
{
    const auto wad = (std::filesystem::path(testmaps_dir) / "deprecated" / "free_wad.wad").generic_string();
    return Sub002Compile(name, FilmMapText(p, wad), extra_args);
}

TEST(testmapsQ1, nearCoplanarSplitKeepsMaterial)
{
    // the committed map is this generator's text, so it can be given to an old archive by hand: releases up to 1.4549
    // report the leak through the floor, and read the wedge inside the floor as EMPTY when it is compiled without -leaktest
    {
        std::ifstream file(std::filesystem::path(testmaps_dir) / "q1_near_coplanar_film.map", std::ios::binary);
        ASSERT_TRUE(file.good());
        std::string committed((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        std::erase(committed, '\r');
        const std::string header = "// NEW_390";
        ASSERT_EQ(0u, committed.rfind(header, 0)) << "the map starts with its comment";
        committed.erase(0, committed.find("// Game:"));
        EXPECT_EQ(FilmMapText({}, "deprecated/free_wad.wad"), committed);
    }
    for (const auto &extra_args : sub002_tree_modes) {
        SCOPED_TRACE(extra_args.back());
        std::filesystem::remove(std::filesystem::path(testmaps_dir) / "q1_near_coplanar_film.prt");
        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_near_coplanar_film.map", extra_args);
        FilmCheck({}, bsp, prt);
    }
}

TEST(testmapsQ1, nearCoplanarSplitNearbyScenes)
{
    // the same defect does not hang on one set of numbers: nearby angles and offsets between the planes, the scene
    // moved, mirrored and turned. Each of these leaked through the floor on release 1.4549 in both tree modes.
    std::vector<std::pair<std::string, film_params_t>> scenes;
    auto add = [&](const std::string &name, auto &&change) {
        film_params_t p;
        change(p);
        scenes.emplace_back(name, p);
    };
    add("slope_up", [](film_params_t &p) { p.slope += 0.5; });
    add("slope_down", [](film_params_t &p) { p.slope -= 0.5; });
    add("tilt_double", [](film_params_t &p) { p.tilt *= 2; });
    add("tilt_half", [](film_params_t &p) { p.tilt /= 2; });
    add("gap_wider", [](film_params_t &p) { p.gap *= 1.5; });
    add("gap_narrower", [](film_params_t &p) { p.gap /= 1.5; });
    add("moved", [](film_params_t &p) { p.offset = {37.5, -21.25, 13.0}; });
    add("mirrored", [](film_params_t &p) { p.mirror = true; });
    add("turned", [](film_params_t &p) { p.yaw += 90; });
    for (const auto &[name, p] : scenes) {
        for (const auto &extra_args : sub002_tree_modes) {
            SCOPED_TRACE(fmt::format("{} {}", name, extra_args.back()));
            std::optional<std::tuple<mbsp_t, bspxentries_t, std::optional<prtfile_t>>> compiled;
            try {
                compiled = FilmCompile("film_" + name, p, extra_args);
            } catch (const std::exception &e) {
                ADD_FAILURE() << "the room leaks: " << e.what();
                continue;
            }
            FilmCheck(p, std::get<0>(*compiled), std::get<2>(*compiled));
        }
    }
}

TEST(testmapsQ1, nearCoplanarSplitRealGapStillLeaks)
{
    // the other direction: refusing a split plane must not seal a room by filling. The same scene with a real hole
    // through the floor where A crosses it must leak, in both tree modes, and get no portal file.
    for (const bool mirror : {false, true}) {
        for (const auto &extra_args : sub002_tree_modes) {
            SCOPED_TRACE(fmt::format("mirror {} {}", mirror, extra_args.back()));
            film_params_t p;
            p.open_floor = true;
            p.mirror = mirror;
            const auto paths = Sub002Paths("film_open_floor");
            const auto wad = (std::filesystem::path(testmaps_dir) / "deprecated" / "free_wad.wad").generic_string();
            std::ofstream(paths.map) << FilmMapText(p, wad);
            auto compile = [&]() { LoadTestmap(paths.map, paths.bsp, extra_args); };
            EXPECT_THAT(compile,
                testing::ThrowsMessage<std::exception>(testing::HasSubstr("Aborting because -leaktest was used.")));
            EXPECT_FALSE(std::filesystem::exists(paths.prt));
            EXPECT_TRUE(std::filesystem::exists(paths.pts));
        }
    }
}

TEST(testmapsQ1, nearCoplanarSplitInvalidBrushRefused)
{
    // refusing split planes must not turn an invalid brush into material. A box whose planes contradict one another
    // (no interior) in the turned scene, and a box with no top (half-spaces reaching the world's edge) in the axial
    // room, are refused with a warning naming them, as before: neither becomes solid, and each room still seals, the
    // turned one with its film kept. (A box with no top in the TURNED scene is not refused: hull 0 becomes two leaves
    // with exit 0, on release 1.4549 as on this one. That is README's known limit, not asserted here.)
    auto log_of = [](const std::filesystem::path &map) {
        std::ifstream log(std::filesystem::path(map).replace_extension(".log"));
        EXPECT_TRUE(log.good()) << "qbsp wrote no log beside the map";
        return std::string((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>());
    };
    const auto wad = (std::filesystem::path(testmaps_dir) / "deprecated" / "free_wad.wad").generic_string();
    film_params_t p;
    auto contradiction = FilmBox({-110, 60, 10}, {-80, 90, 30});
    contradiction.push_back({{0, 0, -1}, -50}); // z >= 50 and z <= 30
    p.extra = {contradiction};
    for (const auto &extra_args : sub002_tree_modes) {
        SCOPED_TRACE(extra_args.back());
        {
            SCOPED_TRACE("contradiction, turned scene");
            const auto paths = Sub002Paths("film_contradiction");
            std::ofstream(paths.map) << FilmMapText(p, wad);
            const auto [bsp, bspx, prt] = LoadTestmap(paths.map, paths.bsp, extra_args);
            ASSERT_TRUE(prt.has_value());
            const film_xform_t x(p);
            for (const qvec3d &air : {qvec3d{-95, 75, 20}, qvec3d{-95, 75, 40}, qvec3d{-95, 75, 60}}) {
                SCOPED_TRACE(fmt::format("the box's place {} (scene frame)", air));
                EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, x.point(air)));
            }
            film_params_t plain;
            const film_scene_t s = FilmScene(plain);
            int floor_material = 0;
            for (const qvec3d &q : FilmGapPoints(s, plain)) {
                if (q[2] < 0 && FilmSourceDepth(s, q) >= 0.05) {
                    floor_material++;
                    EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, x.point(q))) << fmt::format("gap point {}", q);
                }
            }
            EXPECT_GE(floor_material, 40);
            EXPECT_NE(std::string::npos, log_of(paths.map).find("no visible sides on brush"));
        }
        {
            SCOPED_TRACE("no top, axial room");
            auto open_top = Sub002Box({60, 60, 10}, {90, 90, 30});
            open_top.planes.erase(open_top.planes.begin() + 4); // the +z plane
            const auto paths = Sub002Paths("film_open_top");
            std::ofstream(paths.map) << Sub002MapText({open_top});
            const auto [bsp, bspx, prt] = LoadTestmap(paths.map, paths.bsp, extra_args);
            ASSERT_TRUE(prt.has_value());
            for (const qvec3d &air : {qvec3d{75, 75, 20}, qvec3d{75, 75, 100}, qvec3d{75, 75, 250}}) {
                SCOPED_TRACE(fmt::format("the box's place {}", air));
                EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, air));
            }
            EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, {-200, -200, 40}));
            EXPECT_NE(std::string::npos, log_of(paths.map).find("brush bounds out of range"));
        }
    }
}

// ---------------------------------------------------------------------------------------------
// One face of a brush written several times (NEW_390). An editor welding surfaces can write a brush's face as several
// planes that differ by a few millionths of a radian and a few hundred-thousandths of a unit: distinct planes to the map
// loader (normals more than NORMAL_EPSILON apart), and within qbsp's -epsilon (0.0001) of one another over the face.
// CreateBrushWindings clipped each by the others, every one lay "on" the others, and all lost their windings, so the
// brush had no side there. Seen on an Auto-Pigeon re-bent corridor (NEW_381 seed 1184: a brick with five such faces,
// world-sized caps, nine halves rejected as bogus, three brushes removed from a split, a leak through solid). Here, a
// pillar standing in the axial room with its top written three times: on release 1.4549 the whole pillar is EMPTY.
// ---------------------------------------------------------------------------------------------

struct coincident_top_t
{
    int copies = 3;
    double tilt = 4e-6; // radians, each copy about a different horizontal axis
    double step = 2e-5; // each copy this much higher at the pillar's axis
    qvec3d centre{30, 20, 0};
    bool mirrored = false; // the copies turn the other way round the pillar
};

static sub002_brush_t CoincidentTopPillar(const coincident_top_t &c, double size = 10, double height = 20)
{
    auto pillar = Sub002Box({c.centre[0] - size / 2, c.centre[1] - size / 2, -1},
        {c.centre[0] + size / 2, c.centre[1] + size / 2, height});
    for (int i = 1; i <= c.copies; i++) {
        const double angle = (c.mirrored ? -1 : 1) * 2 * Q_PI * i / c.copies;
        const qvec3d n = qv::normalize(qvec3d{c.tilt * cos(angle), c.tilt * sin(angle), 1});
        pillar.planes.push_back({n, qv::dot(n, qvec3d{c.centre[0], c.centre[1], height + i * c.step})});
    }
    return pillar;
}

TEST(testmapsQ1, coincidentFacesKeepTheirBrush)
{
    const std::vector<std::pair<std::string, std::pair<coincident_top_t, sub002_xform_t>>> scenes = [] {
        std::vector<std::pair<std::string, std::pair<coincident_top_t, sub002_xform_t>>> v;
        auto add = [&](const std::string &name, auto &&change, sub002_xform_t xform = {}) {
            coincident_top_t c;
            change(c);
            v.push_back({name, {c, xform}});
        };
        add("three", [](coincident_top_t &) {});
        add("two", [](coincident_top_t &c) { c.copies = 2; });
        add("five", [](coincident_top_t &c) { c.copies = 5; });
        add("tilt_small", [](coincident_top_t &c) { c.tilt = 2e-6; });
        add("tilt_large", [](coincident_top_t &c) { c.tilt = 8e-6; });
        add("level", [](coincident_top_t &c) { c.step = 0; });
        add("step_wider", [](coincident_top_t &c) { c.step = 5e-5; });
        add("mirrored", [](coincident_top_t &c) { c.mirrored = true; c.centre = {30, -20, 0}; });
        add("moved", [](coincident_top_t &) {}, sub002_xform_t{0, {37.5, -21.25, 13}});
        add("turned", [](coincident_top_t &) {}, sub002_xform_t{90, {0, 0, 0}});
        // the controls: copies 0.0003 apart are distinct faces (the lowest bounds the pillar), and in the room turned
        // 15 degrees the copies do not all lie on one another; both compiled right before the repair as well
        add("distinct", [](coincident_top_t &c) { c.step = 3e-4; });
        add("turned_15", [](coincident_top_t &) {}, sub002_xform_t{15, {0, 0, 0}});
        return v;
    }();
    for (const auto &[name, scene] : scenes) {
        const auto &[c, xform] = scene;
        for (const auto &extra_args : sub002_tree_modes) {
            SCOPED_TRACE(fmt::format("{} {}", name, extra_args.back()));
            const auto [bsp, bspx, prt] =
                Sub002Compile("coincident_" + name, Sub002MapText({CoincidentTopPillar(c)}, sub002_east_t::WALL, xform),
                    extra_args);
            ASSERT_TRUE(prt.has_value());
            const qvec3d &o = c.centre;
            for (const qvec3d &inside : {o + qvec3d{0, 0, 5}, o + qvec3d{0, 0, 19.5}, o + qvec3d{3, -3, 19.95},
                     o + qvec3d{-4.5, 4.5, 10}}) {
                SCOPED_TRACE(fmt::format("pillar {}", inside));
                EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, xform.point(inside)));
            }
            for (const qvec3d &air : {o + qvec3d{0, 0, 20.5}, o + qvec3d{0, 0, 50}, o + qvec3d{5.5, 0, 10}}) {
                SCOPED_TRACE(fmt::format("air {}", air));
                EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, 0, xform.point(air)));
            }
            EXPECT_NE(nullptr,
                BSP_FindFaceAtPoint(&bsp, &bsp.dmodels[0], xform.point(o + qvec3d{1, 1, 20}), xform.turn({0, 0, 1})))
                << "the pillar's top is not drawn";
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Two slabs exactly PLANESIDE_EPSILON apart (NEW_396). SplitBrush cuts the node volume when the plane is reached by
// PLANESIDE_EPSILON or more on both sides, but a brush BoxOnPlaneSide calls one-sided is handed to that child whole and
// never reaches SplitBrush. BoxOnPlaneSide's axial test compared a coordinate with `dist - PLANESIDE_EPSILON`, a sum
// that rounds: for a wall fragment ending at z = 16 and a split at z = 16.001 it said "front only" (16 < 16 is false),
// while SplitBrush measured 16 - 16.001 = -0.0010000000000012 and cut the volume. The 0.001-thick child between the
// slabs' planes got the volume and none of the walls that cross it: an EMPTY film through the room's walls, and the
// outside flood leaked through it. 0.0009 (nobody splits) and 0.00101 (everybody splits) were consistent and sealed.
// Every expectation below is read off the source: the room is sealed, so it must seal; the walls and slabs are solid.
// The slit itself is source air thinner than EDGE_LENGTH_EPSILON: README's thin-leaf known limit, not asserted here.
// ---------------------------------------------------------------------------------------------

struct slit_params_t
{
    int64_t gap_um = 1000; // the slit's width, millionths of a unit (so the map text is the exact decimal)
    char axis = 'z'; // the slit's normal: the slabs' z axis is written along this world axis
    std::array<int64_t, 3> offset_um{0, 0, 0}; // the slabs moved by this, millionths of a unit
    bool mirror = false; // the slabs mirrored along the slit's normal
    bool swap = false; // slab B written before slab A
    double yaw = 0; // the slabs turned about the world z axis through the origin, degrees
    bool open = false; // a real 32 x 32 hole through the +y wall, at x, z in [-16, 16]
};

// the world axis the slabs' own axis `i` is written along (axis 'y' and 'x' swap two axes: a reflection)
static int SlitWorldAxis(const slit_params_t &p, int i)
{
    static constexpr int perm_z[3] = {0, 1, 2}, perm_y[3] = {0, 2, 1}, perm_x[3] = {2, 1, 0};
    return (p.axis == 'z' ? perm_z : p.axis == 'y' ? perm_y : perm_x)[i];
}

// a point of the slabs' frame (millionths) in the world, as the map text writes it
static qvec3d SlitPoint(const slit_params_t &p, const std::array<int64_t, 3> &slab)
{
    std::array<int64_t, 3> w{};
    for (int i = 0; i < 3; i++) {
        w[SlitWorldAxis(p, i)] = slab[i];
    }
    if (p.mirror) {
        w[SlitWorldAxis(p, 2)] = -w[SlitWorldAxis(p, 2)];
    }
    // an integer number of millionths divided by 1e6 is the double nearest the decimal, as the map loader reads it
    qvec3d q{w[0] / 1e6, w[1] / 1e6, w[2] / 1e6};
    if (p.yaw != 0) {
        const double a = p.yaw * Q_PI / 180.0;
        q = {q[0] * cos(a) - q[1] * sin(a), q[0] * sin(a) + q[1] * cos(a), q[2]};
    }
    for (int i = 0; i < 3; i++) {
        q[i] = (p.yaw != 0 ? q[i] + p.offset_um[i] / 1e6 : (w[i] + p.offset_um[i]) / 1e6) + 0.0;
    }
    return q;
}

// a point of the slabs' frame given in units, for probing
static qvec3d SlitProbe(const slit_params_t &p, const qvec3d &slab)
{
    return SlitPoint(p, {std::llround(slab[0] * 1e6), std::llround(slab[1] * 1e6), std::llround(slab[2] * 1e6)});
}

static std::string SlitMapText(const slit_params_t &p)
{
    using box_t = std::array<std::array<int64_t, 3>, 2>;
    constexpr int64_t U = 1000000;
    // the face order and points of NEW_381D's generator: +z, -z, +y, -y, +x, -x, three corners each
    auto faces = [](const std::array<int64_t, 3> &lo, const std::array<int64_t, 3> &hi) {
        const int64_t x0 = lo[0], y0 = lo[1], z0 = lo[2], x1 = hi[0], y1 = hi[1], z1 = hi[2];
        using pt = std::array<int64_t, 3>;
        return std::array<std::array<pt, 3>, 6>{{{{{x1, y1, z1}, {x1, y0, z1}, {x0, y0, z1}}},
            {{{x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0}}}, {{{x1, y1, z0}, {x1, y1, z1}, {x0, y1, z1}}},
            {{{x0, y0, z0}, {x0, y0, z1}, {x1, y0, z1}}}, {{{x1, y0, z0}, {x1, y0, z1}, {x1, y1, z1}}},
            {{{x0, y1, z0}, {x0, y1, z1}, {x0, y0, z1}}}}};
    };
    std::vector<box_t> walls{{{{-464 * U, -464 * U, -464 * U}, {-448 * U, 464 * U, 464 * U}}},
        {{{448 * U, -464 * U, -464 * U}, {464 * U, 464 * U, 464 * U}}},
        {{{-464 * U, -464 * U, -464 * U}, {464 * U, -448 * U, 464 * U}}}, box_t{}, // +y, below
        {{{-464 * U, -464 * U, -464 * U}, {464 * U, 464 * U, -448 * U}}},
        {{{-464 * U, -464 * U, 448 * U}, {464 * U, 464 * U, 464 * U}}}};
    if (!p.open) {
        walls[3] = {{{-464 * U, 448 * U, -464 * U}, {464 * U, 464 * U, 464 * U}}};
    } else {
        walls.erase(walls.begin() + 3);
        walls.push_back({{{-464 * U, 448 * U, -464 * U}, {-16 * U, 464 * U, 464 * U}}});
        walls.push_back({{{16 * U, 448 * U, -464 * U}, {464 * U, 464 * U, 464 * U}}});
        walls.push_back({{{-16 * U, 448 * U, -464 * U}, {16 * U, 464 * U, -16 * U}}});
        walls.push_back({{{-16 * U, 448 * U, 16 * U}, {16 * U, 464 * U, 464 * U}}});
    }
    auto num = [](double v) { return fmt::format("{}", v + 0.0); };
    auto face_line = [&](const std::array<qvec3d, 3> &f) {
        std::string s = "   ";
        for (const auto &q : f) {
            s += fmt::format(" ( {} {} {} )", num(q[0]), num(q[1]), num(q[2]));
        }
        return s + " wall 0 0 0 1 1\n";
    };
    std::string text = "// entity 0\n{\n  \"classname\" \"worldspawn\"\n";
    int n = 0;
    for (const auto &w : walls) {
        text += fmt::format("  // brush {}\n  {{\n", n++);
        for (const auto &f : faces(w[0], w[1])) {
            std::array<qvec3d, 3> q;
            for (int i = 0; i < 3; i++) {
                q[i] = {f[i][0] / 1e6, f[i][1] / 1e6, f[i][2] / 1e6};
            }
            text += face_line(q);
        }
        text += "  }\n";
    }
    const box_t a{{{0, 0, 0}, {192 * U, 64 * U, 16 * U}}};
    const box_t b{{{0, 0, 16 * U + p.gap_um}, {192 * U, 64 * U, 32 * U + p.gap_um}}};
    // a reflection turns the faces inside out unless their points are written in the other order
    const bool reflected = p.mirror != (p.axis != 'z');
    for (const box_t &slab : p.swap ? std::vector<box_t>{b, a} : std::vector<box_t>{a, b}) {
        text += fmt::format("  // brush {}\n  {{\n", n++);
        for (const auto &f : faces(slab[0], slab[1])) {
            std::array<qvec3d, 3> q{SlitPoint(p, f[0]), SlitPoint(p, f[1]), SlitPoint(p, f[2])};
            if (reflected) {
                std::swap(q[0], q[2]);
            }
            text += face_line(q);
        }
        text += "  }\n";
    }
    text += "}\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"380 380 380\"\n}\n";
    return text;
}

static void SlitCheck(const slit_params_t &p, const mbsp_t &bsp, const std::optional<prtfile_t> &prt)
{
    // sealed: -leaktest did not throw, and the portal file is this compile's own
    ASSERT_TRUE(prt.has_value());
    EXPECT_FALSE(prt->portals.empty());
    ASSERT_FALSE(bsp.dclipnodes.empty());

    const double g = p.gap_um / 1e6;
    // the room's air: the player, and air at the slit's height away from the slabs, in every hull
    const int k = SlitWorldAxis(p, 2);
    const double slit = SlitProbe(p, {96, 32, 16 + g / 2})[k];
    std::vector<qvec3d> air{{380, 380, 380}};
    {
        qvec3d q{-300, -300, -300};
        q[k] = slit;
        air.push_back(q);
    }
    for (const qvec3d &q : air) {
        for (int hullnum = 0; hullnum < 3; hullnum++) {
            SCOPED_TRACE(fmt::format("room air {} hull {}", q, hullnum));
            EXPECT_EQ(CONTENTS_EMPTY, Sub002Contents(bsp, hullnum, q));
        }
    }
    // the slabs are solid (their middles are 8 units from any face)
    for (const qvec3d &q : {SlitProbe(p, {96, 32, 8}), SlitProbe(p, {96, 32, 24 + g}), SlitProbe(p, {20, 10, 2}),
             SlitProbe(p, {180, 60, 30 + g})}) {
        SCOPED_TRACE(fmt::format("slab {}", q));
        EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, 0, q));
    }
    // the four walls the slit's planes cross are solid at the slit's height, in every hull: where the flood went through
    int wall_points = 0;
    for (int a = 0; a < 3; a++) {
        if (a == k) {
            continue;
        }
        const int c = 3 - a - k;
        for (const double side : {-456.0, 456.0}) {
            for (const double along : {-400.0, -200.0, 0.0, 96.0, 224.0, 400.0}) {
                qvec3d q;
                q[a] = side;
                q[k] = slit;
                q[c] = along;
                if (p.open && a == 1 && side > 0 && fabs(q[0]) < 16.5 && fabs(q[2]) < 16.5) {
                    continue; // the hole
                }
                wall_points++;
                for (int hullnum = 0; hullnum < 3; hullnum++) {
                    SCOPED_TRACE(fmt::format("wall {} hull {}", q, hullnum));
                    EXPECT_EQ(CONTENTS_SOLID, Sub002Contents(bsp, hullnum, q));
                }
            }
        }
    }
    EXPECT_GE(wall_points, 23);
}

static std::vector<std::pair<std::string, slit_params_t>> SlitArrangements()
{
    std::vector<std::pair<std::string, slit_params_t>> v;
    auto add = [&](const std::string &name, auto &&change) {
        slit_params_t p;
        change(p);
        v.emplace_back(name, p);
    };
    add("axial", [](slit_params_t &) {});
    add("normal_y", [](slit_params_t &p) { p.axis = 'y'; });
    add("normal_x", [](slit_params_t &p) { p.axis = 'x'; });
    add("moved", [](slit_params_t &p) { p.offset_um = {3500000, -7250000, 1125000}; });
    add("moved_far", [](slit_params_t &p) { p.offset_um = {-100250000, 37000000, -200500000}; });
    add("mirrored", [](slit_params_t &p) { p.mirror = true; });
    add("swapped", [](slit_params_t &p) { p.swap = true; });
    add("turned_30", [](slit_params_t &p) { p.yaw = 30; });
    return v;
}

TEST(testmapsQ1, exactEpsilonSlitSeals)
{
    // the committed map is NEW_381D's witness, and this generator's text: release 1.4552 leaks through the +y wall
    {
        std::ifstream file(std::filesystem::path(testmaps_dir) / "q1_exact_epsilon_slit.map", std::ios::binary);
        ASSERT_TRUE(file.good());
        std::string committed((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        std::erase(committed, '\r');
        ASSERT_EQ(0u, committed.rfind("// NEW_396", 0)) << "the map starts with its comment";
        committed.erase(0, committed.find("// entity 0"));
        EXPECT_EQ(SlitMapText({}), committed);
    }
    for (const auto &extra_args : sub002_tree_modes) {
        SCOPED_TRACE(extra_args.back());
        std::filesystem::remove(std::filesystem::path(testmaps_dir) / "q1_exact_epsilon_slit.prt");
        const auto [bsp, bspx, prt] = LoadTestmapQ1("q1_exact_epsilon_slit.map", extra_args);
        SlitCheck({}, bsp, prt);
    }
}

TEST(testmapsQ1, exactEpsilonSlitLadder)
{
    // 0.0009 and 0.00101 on either side of the tolerance, and exactly 0.001, with the slabs' normal along each axis,
    // moved, mirrored, written in the other order and turned: every room is sealed and must seal, in both tree modes.
    // On release 1.4552's sources all 16 compiles at exactly 0.001 leak; the 32 beside it seal there too.
    for (const int64_t gap : {900, 1000, 1010}) {
        for (auto [name, p] : SlitArrangements()) {
            p.gap_um = gap;
            for (const auto &extra_args : sub002_tree_modes) {
                SCOPED_TRACE(fmt::format("gap {} {} {}", gap / 1e6, name, extra_args.back()));
                std::optional<std::tuple<mbsp_t, bspxentries_t, std::optional<prtfile_t>>> compiled;
                try {
                    compiled = Sub002Compile("slit_" + name, SlitMapText(p), extra_args);
                } catch (const std::exception &e) {
                    ADD_FAILURE() << "the sealed room leaks: " << e.what();
                    continue;
                }
                SlitCheck(p, std::get<0>(*compiled), std::get<2>(*compiled));
            }
        }
    }
}

TEST(testmapsQ1, exactEpsilonSlitRealOpeningStillLeaks)
{
    // the other direction: the same rooms with a real 32 x 32 hole through the +y wall must leak, in both tree modes,
    // at exactly 0.001 and beside it, and get no portal file. Making the box test agree with SplitBrush seals nothing.
    for (const int64_t gap : {900, 1000, 1010}) {
        for (auto [name, p] : SlitArrangements()) {
            p.gap_um = gap;
            p.open = true;
            for (const auto &extra_args : sub002_tree_modes) {
                SCOPED_TRACE(fmt::format("gap {} {} {}", gap / 1e6, name, extra_args.back()));
                const auto paths = Sub002Paths("slit_open_" + name);
                std::ofstream(paths.map) << SlitMapText(p);
                auto compile = [&]() { LoadTestmap(paths.map, paths.bsp, extra_args); };
                EXPECT_THAT(compile,
                    testing::ThrowsMessage<std::exception>(testing::HasSubstr("Aborting because -leaktest was used.")));
                EXPECT_FALSE(std::filesystem::exists(paths.prt));
                EXPECT_TRUE(std::filesystem::exists(paths.pts));
            }
        }
    }
}

TEST(testmapsQ1, visFanPortalOver64Points)
{
    // NEW_425: DESIGN 150's ideal control. 96 wedge boundaries through one axis cut a portal into 97 points; the
    // geometry is legal, and vis used to refuse the portal file ("portal 25 has too many points", limit 64). Two such
    // fans are stacked so two 97-point portals face each other and the separator search outgrows its cache.
    const auto [qbsp_bsp, qbsp_bspx, prt] = LoadTestmapQ1("q1_vis_fan_97_point_portal.map");
    ASSERT_TRUE(prt);
    size_t widest = 0;
    for (const auto &portal : prt->portals) {
        widest = std::max(widest, portal.winding.size());
    }
    EXPECT_EQ(97u, widest) << "the pencil of 96 planes writes portals of 96 + 1 points";
    EXPECT_EQ(4, std::count_if(prt->portals.begin(), prt->portals.end(),
                     [](const prtfile_portal_t &portal) { return portal.winding.size() == 97; }))
        << "over and under each half-disc";
    ASSERT_GT(widest, 64u) << "the map must exercise the old limit";

    // the full flood, not -fast: ClipStackWinding and the separator search see the 97-point winding
    const auto [bsp, bspx, lit] = QbspVisLight_Q1("q1_vis_fan_97_point_portal.map", {}, runvis_t::yes);
    ASSERT_FALSE(bsp.dvis.bits.empty());
    const auto vis = DecompressAllVis(&bsp);

    // The oracle is the room, not the compiler: two air points joined by a straight segment that crosses no solid
    // are in leaves that see each other. A visibility change may add visible leaves, never lose one.
    std::vector<qvec3d> points;
    for (double x = -608; x < 0; x += 96) {
        for (double y = -128; y < 816; y += 96) {
            for (double z : {16.0, 64.0, 112.0, 160.0, 208.0}) {
                if (BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], {x, y, z})->contents == CONTENTS_EMPTY) {
                    points.emplace_back(x, y, z);
                }
            }
        }
    }
    ASSERT_GT(points.size(), 250u);
    auto clear = [&](const qvec3d &a, const qvec3d &b) {
        const int steps = static_cast<int>(qv::length(b - a) / 2.0) + 1;
        for (int i = 1; i < steps; i++) {
            const qvec3d p = a + (b - a) * (static_cast<double>(i) / steps);
            if (BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], p)->contents != CONTENTS_EMPTY) {
                return false;
            }
        }
        return true;
    };
    size_t clear_pairs = 0, clear_over_the_fan = 0;
    for (size_t i = 0; i < points.size(); i++) {
        const mleaf_t *a = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], points[i]);
        for (size_t j = i + 1; j < points.size(); j++) {
            const mleaf_t *b = BSP_FindLeafAtPoint(&bsp, &bsp.dmodels[0], points[j]);
            if (a == b || !clear(points[i], points[j])) {
                continue;
            }
            clear_pairs++;
            // inside the half-annulus (radius < 293) and outside it (radius > 358), around its axis (-512, 1024/pi)
            const auto radius = [](const qvec3d &p) { return qv::length(qvec2d(p[0] + 512, p[1] - 1024 / Q_PI)); };
            if ((radius(points[i]) < 293 && radius(points[j]) > 358) ||
                (radius(points[j]) < 293 && radius(points[i]) > 358)) {
                clear_over_the_fan++;
            }
            EXPECT_TRUE(Pvs_LeafVisible(&bsp, vis.at(a->visofs), b))
                << points[i] << " and " << points[j] << " see each other through air";
            EXPECT_TRUE(Pvs_LeafVisible(&bsp, vis.at(b->visofs), a))
                << points[j] << " and " << points[i] << " see each other through air";
        }
    }
    EXPECT_GT(clear_pairs, 1000u);
    EXPECT_GT(clear_over_the_fan, 0u) << "some sight lines cross the fan's wide portal";
}

/*
 * NEW_1071 (ERICW #18). The faces of a map's brushes, from their planes alone: what the source says is solid and drawn,
 * to be read against the BSP. Shares no code with qbsp: a plane is the three points' cross product, a face is the
 * plane's base polygon clipped by the brush's other planes.
 */
struct source_face_t
{
    size_t brush;
    qvec3d normal;
    double dist;
    std::string texture;
    std::vector<qvec3d> poly;
};

struct source_brush_t
{
    std::vector<std::pair<qvec3d, double>> planes; // the brush is where normal . x <= dist for every plane
    std::vector<std::string> textures;
};

static std::vector<source_brush_t> ParseSourceBrushes(const std::string &text)
{
    std::vector<source_brush_t> brushes;
    std::istringstream in(text);
    std::string line;
    int depth = 0;
    while (std::getline(in, line)) {
        const size_t first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos || line.compare(first, 2, "//") == 0) {
            continue;
        }
        if (line[first] == '{') {
            if (++depth == 2) {
                brushes.emplace_back();
            }
        } else if (line[first] == '}') {
            --depth;
        } else if (line[first] == '(' && depth == 2) {
            double v[9];
            char texture[256];
            if (std::sscanf(line.c_str() + first, "( %lf %lf %lf ) ( %lf %lf %lf ) ( %lf %lf %lf ) %255s", &v[0], &v[1],
                    &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], texture) == 10) {
                const qvec3d p1{v[0], v[1], v[2]}, p2{v[3], v[4], v[5]}, p3{v[6], v[7], v[8]};
                const qvec3d normal = qv::normalize(qv::cross(p1 - p2, p3 - p2));
                brushes.back().planes.emplace_back(normal, qv::dot(normal, p1));
                brushes.back().textures.emplace_back(texture);
            }
        }
    }
    return brushes;
}

static std::vector<source_face_t> SourceFaces(const std::vector<source_brush_t> &brushes)
{
    std::vector<source_face_t> faces;
    for (size_t b = 0; b < brushes.size(); b++) {
        for (size_t i = 0; i < brushes[b].planes.size(); i++) {
            const auto &[n, d] = brushes[b].planes[i];
            const qvec3d up = std::fabs(n[2]) < 0.9 ? qvec3d{0, 0, 1} : qvec3d{1, 0, 0};
            const qvec3d u = qv::normalize(qv::cross(n, up));
            const qvec3d v = qv::cross(n, u);
            const qvec3d c = n * d;
            std::vector<qvec3d> poly{c - u * 1e5 - v * 1e5, c + u * 1e5 - v * 1e5, c + u * 1e5 + v * 1e5, c - u * 1e5 + v * 1e5};
            for (size_t j = 0; j < brushes[b].planes.size() && !poly.empty(); j++) {
                if (j == i) {
                    continue;
                }
                const auto &[n2, d2] = brushes[b].planes[j];
                std::vector<qvec3d> kept;
                for (size_t k = 0; k < poly.size(); k++) {
                    const qvec3d &a = poly[k], &e = poly[(k + 1) % poly.size()];
                    const double da = qv::dot(n2, a) - d2, de = qv::dot(n2, e) - d2;
                    if (da <= 0) {
                        kept.push_back(a);
                    }
                    if ((da < 0 && de > 0) || (de < 0 && da > 0)) {
                        kept.push_back(a + (e - a) * (da / (da - de)));
                    }
                }
                poly = std::move(kept);
            }
            if (poly.size() >= 3) {
                faces.push_back({b, n, d, brushes[b].textures[i], std::move(poly)});
            }
        }
    }
    return faces;
}

struct source_probe_audit_t
{
    size_t probes = 0, not_solid = 0, undrawn = 0;
    std::vector<std::string> first_failures;
};

/* Points on a face's polygon (half a unit inside its edges), 0.25 in front of which no other brush stands: the compiled
 * point behind must be solid and a face of the BSP must draw the point. Textures in `skip` are not asked (they are not
 * drawn, or face the void the outside fill removes). */
static source_probe_audit_t AuditSourceFaces(const mbsp_t &bsp, const std::vector<source_brush_t> &brushes,
    const std::vector<source_face_t> &faces, const std::set<std::string> &skip, double samples_per_face = 2500.0)
{
    source_probe_audit_t audit;
    const dmodelh2_t *world = &bsp.dmodels[0];
    // each brush's box, so that "is another brush in front of this point" costs one box test for almost every brush
    std::vector<std::pair<qvec3d, qvec3d>> boxes(brushes.size(), {qvec3d{1e30, 1e30, 1e30}, qvec3d{-1e30, -1e30, -1e30}});
    for (const auto &f : faces) {
        for (const qvec3d &p : f.poly) {
            for (int k = 0; k < 3; k++) {
                boxes[f.brush].first[k] = std::min(boxes[f.brush].first[k], p[k]);
                boxes[f.brush].second[k] = std::max(boxes[f.brush].second[k], p[k]);
            }
        }
    }
    for (const auto &face : faces) {
        if (skip.count(face.texture)) {
            continue;
        }
        const qvec3d up = std::fabs(face.normal[2]) < 0.9 ? qvec3d{0, 0, 1} : qvec3d{1, 0, 0};
        const qvec3d u = qv::normalize(qv::cross(face.normal, up));
        const qvec3d v = qv::cross(face.normal, u);
        const qvec3d c = face.normal * face.dist;
        double lo[2] = {1e30, 1e30}, hi[2] = {-1e30, -1e30};
        double area2 = 0;
        for (size_t k = 0; k < face.poly.size(); k++) {
            const qvec3d &a = face.poly[k], &e = face.poly[(k + 1) % face.poly.size()];
            const double au = qv::dot(a, u), av = qv::dot(a, v);
            lo[0] = std::min(lo[0], au), hi[0] = std::max(hi[0], au);
            lo[1] = std::min(lo[1], av), hi[1] = std::max(hi[1], av);
            area2 += au * qv::dot(e, v) - av * qv::dot(e, u);
        }
        const double step = std::max(1.0, std::sqrt(std::fabs(area2) / 2 / samples_per_face));
        const auto &own = brushes[face.brush];
        for (double x = lo[0]; x <= hi[0]; x += step) {
            for (double y = lo[1]; y <= hi[1]; y += step) {
                const qvec3d point = c + u * (x - qv::dot(c, u)) + v * (y - qv::dot(c, v));
                bool inside_face = true;
                for (const auto &[n2, d2] : own.planes) {
                    if (qv::dot(n2, face.normal) < 0.9999999 && qv::dot(n2, point) - d2 > -0.5) {
                        inside_face = false;
                        break;
                    }
                }
                if (!inside_face) {
                    continue;
                }
                const qvec3d front = point + face.normal * 0.25;
                bool covered = false;
                for (size_t b = 0; b < brushes.size() && !covered; b++) {
                    const auto &[lo_b, hi_b] = boxes[b];
                    covered = b != face.brush && front[0] >= lo_b[0] && front[0] <= hi_b[0] && front[1] >= lo_b[1] &&
                              front[1] <= hi_b[1] && front[2] >= lo_b[2] && front[2] <= hi_b[2] &&
                              std::all_of(brushes[b].planes.begin(), brushes[b].planes.end(),
                                  [&](const auto &pl) { return qv::dot(pl.first, front) - pl.second <= 0; });
                }
                if (covered) {
                    continue;
                }
                audit.probes++;
                const bool solid = BSP_FindContentsAtPoint(&bsp, 0, world, point - face.normal * 0.25) == CONTENTS_SOLID;
                const bool drawn = FaceDrawingPoint(bsp, point, face.normal, 0.05) != nullptr;
                audit.not_solid += !solid;
                audit.undrawn += !drawn;
                if ((!solid || !drawn) && audit.first_failures.size() < 5) {
                    audit.first_failures.push_back(
                        fmt::format("brush {} {} at {}: {}{}", face.brush, face.texture, point, solid ? "" : "not solid ", drawn ? "" : "undrawn"));
                }
            }
        }
    }
    return audit;
}

TEST(testmapsQ1, pipeElbowFilmKeepsItsFaces)
{
    // NEW_1071, ERICW #18. A generated 32-sided pipe elbow's brush, with four neighbours and six brushes sealing the room (the
    // reduction of AUT's PIPES row, testmaps/q1_pipe_elbow_film.map): releases up to 1.4549 keep every brush solid and draw every
    // face; 1.4552 on compile part of the pipe brush as air (the point below is inside it, 0.55 deep) and draw no face there,
    // exit 0, one warning "sides not found". The expectation is the source's: from the map's planes alone, every sampled
    // point of every drawn face has solid behind it and a face of the BSP on it.
    const std::filesystem::path map = std::filesystem::path(testmaps_dir) / "q1_pipe_elbow_film.map";
    const std::string text = [&] {
        std::ifstream in(map);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }();
    const auto brushes = ParseSourceBrushes(text);
    ASSERT_EQ(11u, brushes.size());
    const auto faces = SourceFaces(brushes);
    for (const std::vector<std::string> &extra_args : {std::vector<std::string>{}, std::vector<std::string>{"-forcegoodtree"}}) {
        SCOPED_TRACE(extra_args.empty() ? "default tree" : extra_args.back());
        const mbsp_t bsp = CompileTestmapQ1WithoutCheckBsp("q1_pipe_elbow_film.map", extra_args);
        EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], qvec3d{342.445, 135.721, 69.908}))
            << "inside an authored brush";
        const auto audit = AuditSourceFaces(bsp, brushes, faces, {"skip", "AUPTEST1"});
        EXPECT_GT(audit.probes, 3000u) << "the audit looked at the pipe's faces";
        EXPECT_EQ(0u, audit.not_solid) << "authored solid compiled as air";
        EXPECT_EQ(0u, audit.undrawn) << "authored surface with no face";
        for (const auto &failure : audit.first_failures) {
            ADD_FAILURE() << failure;
        }
    }
}

TEST(testmapsQ1, pipeElbowFullFacetIsDrawn)
{
    // NEW_1071, ERICW #18: the whole elbow (testmaps/q1_pipe_elbow_full.map, 272 brushes, AUT PIPES p16) that the 11-brush
    // reduction came from. AUT's drawn-faces reader (buildability/drawn_faces.py, 1446 declared faces) reads 1.4549 as every face
    // drawn and 1.4552 on as one hole: brush 57 face 5, 49 % undrawn, first at the two points below (its `lost_at`), air in front
    // (nothing is within 16 units) and the pipe brush behind. Those points of that face, from the source's own plane.
    const std::filesystem::path map = std::filesystem::path(testmaps_dir) / "q1_pipe_elbow_full.map";
    const std::string text = [&] {
        std::ifstream in(map);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }();
    const auto brushes = ParseSourceBrushes(text);
    ASSERT_EQ(272u, brushes.size());
    const auto &[normal, dist] = brushes[57].planes[5];
    EXPECT_EQ("__TB_empty", brushes[57].textures[5]);
    const qvec3d lost[] = {{332.54, 128.804, 78.538}, {330.596, 129.833, 74.737}};
    for (const std::vector<std::string> &extra_args : {std::vector<std::string>{}, std::vector<std::string>{"-forcegoodtree"}}) {
        SCOPED_TRACE(extra_args.empty() ? "default tree" : extra_args.back());
        const mbsp_t bsp = CompileTestmapQ1WithoutCheckBsp("q1_pipe_elbow_full.map", extra_args);
        for (const qvec3d &reported : lost) {
            SCOPED_TRACE(fmt::format("point {}", reported));
            const qvec3d point = reported - normal * (qv::dot(normal, reported) - dist); // on the source's plane
            EXPECT_NEAR(0.0, qv::length(point - reported), 0.01) << "AUT's point is on the face";
            EXPECT_EQ(CONTENTS_EMPTY, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], point + normal * 0.25));
            EXPECT_EQ(CONTENTS_SOLID, BSP_FindContentsAtPoint(&bsp, 0, &bsp.dmodels[0], point - normal * 0.25));
            EXPECT_NE(nullptr, FaceDrawingPoint(bsp, point, normal, 0.05)) << "no face on the authored surface";
        }
    }
}

TEST(testmapsQ1, pipeElbowFilmControlsStayDrawn)
{
    // NEW_1071, ERICW #18: controls for pipeElbowFilmKeepsItsFaces. Take any one of the five brushes that stand in the room away
    // (the pipe brush alone, or with fewer neighbours): 1.4556 compiled each of these right, and so must every build. The audit
    // is the same, from the source's planes, against the variant's own BSP.
    const std::filesystem::path map = std::filesystem::path(testmaps_dir) / "q1_pipe_elbow_film.map";
    const std::string text = [&] {
        std::ifstream in(map);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }();
    const auto dir = std::filesystem::temp_directory_path() / "ericw-tools-tests-new1071";
    std::filesystem::create_directories(dir);
    for (size_t drop = 0; drop < 5; drop++) {
        // the text without brush `drop` of entity 0: its "{" line to its matching "}" line
        std::string variant;
        std::istringstream in(text);
        std::string line;
        int depth = 0;
        size_t brush = 0;
        bool dropping = false;
        while (std::getline(in, line)) {
            const size_t first = line.find_first_not_of(" \t\r");
            const bool open = first != std::string::npos && line[first] == '{';
            const bool close = first != std::string::npos && line[first] == '}';
            if (open && ++depth == 2) {
                dropping = brush++ == drop;
            }
            if (!dropping) {
                variant += line + "\n";
            }
            if (close && depth-- == 2) {
                dropping = false;
            }
        }
        const auto brushes = ParseSourceBrushes(variant);
        ASSERT_EQ(10u, brushes.size());
        const auto faces = SourceFaces(brushes);
        const auto map_path = dir / "pipe_elbow_control.map";
        std::ofstream(map_path) << variant;
        for (const std::vector<std::string> &extra_args : {std::vector<std::string>{}, std::vector<std::string>{"-forcegoodtree"}}) {
            SCOPED_TRACE(fmt::format("without brush {}, {}", drop, extra_args.empty() ? "default tree" : extra_args.back()));
            const mbsp_t bsp = CompileTestmapQ1WithoutCheckBsp(map_path, extra_args);
            const auto audit = AuditSourceFaces(bsp, brushes, faces, {"skip", "AUPTEST1"});
            EXPECT_GT(audit.probes, 30u) << "some drawn face was looked at (taking brush 1 away leaves only the neighbours')";
            EXPECT_EQ(0u, audit.not_solid);
            EXPECT_EQ(0u, audit.undrawn);
            for (const auto &failure : audit.first_failures) {
                ADD_FAILURE() << failure;
            }
        }
    }
}
