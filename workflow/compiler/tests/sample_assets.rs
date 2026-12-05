//! Compiles the test assets (`tests/assets/`) and checks the result: the small test scene
//! (a game that starts in `test`) and the city (the project as it is).

use std::path::{Path, PathBuf};

use serde_json::{Value, json};
use tinyengine_compiler::compile::{Compiled, compile, compile_with};
use tinyengine_compiler::ir::{
    CELL_CROSSING, CELL_WALK, FACE_HORIZONTAL, IrGame, MAT_UNLIT, NODE_DEAD_END, NODE_JUNCTION,
    PVS_MASKS, ROAD_DIR_SHIFT, ROAD_POS_ONE, degrees_to_angle,
};
use tinyengine_compiler::source::{Options, StartAt};
use tinyengine_compiler::{emit_c, report};

fn assets() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../tests/assets")
}

/// The game that starts in the test map.
fn small() -> Options {
    Options::of("test", &["test", "test_room"])
}

/// The small test map.
fn sample() -> Compiled {
    compile_with(&assets(), &small()).expect("the sample assets compile")
}

/// The object files in alphabetical order: the prefab index order.
const OBJECTS: [&str; 16] = [
    "block_long",
    "block_low",
    "block_tall",
    "building_a",
    "building_b",
    "car",
    "corpse",
    "door",
    "impact",
    "pedestrian",
    "pistol",
    "player",
    "ramp",
    "rifle",
    "sliding_door",
    "streetlamp",
];

/// A copy of the assets in a temp dir.
fn copy_assets() -> (tempfile::TempDir, PathBuf) {
    fn copy(src: &Path, dst: &Path) {
        std::fs::create_dir_all(dst).unwrap();
        for e in std::fs::read_dir(src).unwrap() {
            let p = e.unwrap().path();
            let to = dst.join(p.file_name().unwrap());
            if p.is_dir() {
                copy(&p, &to);
            } else {
                std::fs::copy(&p, &to).unwrap();
            }
        }
    }
    let dir = tempfile::tempdir().unwrap();
    let tmp = dir.path().to_path_buf();
    copy(&assets(), &tmp);
    (dir, tmp)
}

/// Edits a JSON file of a copied assets dir in place.
fn edit(path: &Path, f: impl FnOnce(&mut Value)) {
    let mut v: Value = serde_json::from_str(&std::fs::read_to_string(path).unwrap()).unwrap();
    f(&mut v);
    std::fs::write(path, v.to_string()).unwrap();
}

/// A copy of the assets with the file `file` edited by `f`, compiled as the test project.
fn sample_edited(file: &str, f: impl FnOnce(&mut Value)) -> anyhow::Result<Compiled> {
    let (_d, tmp) = copy_assets();
    edit(&tmp.join(file), f);
    compile_with(&tmp, &small())
}

/// Same as [`sample_edited`] on the test scene.
fn sample_with(f: impl FnOnce(&mut Value)) -> anyhow::Result<Compiled> {
    sample_edited("scenes/test.scene.json", f)
}

/// The error message of a compilation that must fail.
fn error(r: anyhow::Result<Compiled>) -> String {
    match r {
        Ok(_) => panic!("accepted"),
        Err(e) => format!("{e:#}"),
    }
}

fn prefab<'a>(g: &'a IrGame, name: &str) -> &'a tinyengine_compiler::ir::IrPrefab {
    g.prefabs.iter().find(|p| p.name == name).unwrap()
}

#[test]
fn sample_compiles_without_warnings() {
    let c = sample();
    assert!(c.warnings.is_empty(), "{:?}", c.warnings);
    let g = &c.game;
    let names: Vec<&str> = g.prefabs.iter().map(|p| p.name.as_str()).collect();
    assert_eq!(names, OBJECTS);
    assert_eq!((g.start().map.cw, g.start().map.ch), (2, 2));
    // road, sidewalk, and the impostor atlases of the car, the player and the pedestrian.
    assert_eq!(g.textures.len(), 5);
    // building_a has more than 12 triangles, so it gets a box LOD.
    assert!(prefab(g, "building_a").mesh_box.is_some());
    // The car and the characters go straight to their sprites (lod[0] == lod[1]): no far
    // box, although they have more than 12 triangles.
    assert!(prefab(g, "car").mesh_box.is_none());
    assert!(prefab(g, "pedestrian").mesh_box.is_none());
    assert!(prefab(g, "building_b").mesh_box.is_none());
    // building_b's walls are textured.
    assert!(g.meshes[usize::from(prefab(g, "building_b").mesh_full)].has_uvs);
}

#[test]
fn sample_meshes_face_outward_and_sit_on_their_pivot() {
    let g = sample().game;
    // The bottom-centre prefabs (the held and placed props have their origin where the game
    // places them, see `props_have_their_size_pivot_and_lod`).
    // The door is three separate boxes (not convex around one point), checked elsewhere.
    for m in g.meshes.iter().filter(|m| {
        // The door and the limbed characters are several boxes (not convex around one
        // point); each part of a character is checked on its own below.
        !PROPS.iter().any(|p| m.name.starts_with(p))
            && m.name != "door"
            // A door turns around its hinge: its origin is at one end.
            && m.name != "sliding_door"
            && !m.name.starts_with("player")
            && !m.name.starts_with("pedestrian")
    }) {
        assert_eq!(m.bmin[1], 0, "{}: pivot at the bottom", m.name);
        assert!(i32::from(m.bmin[0]) + i32::from(m.bmax[0]) <= 1, "{}: centred in X", m.name);
        assert!(i32::from(m.bmin[2]) + i32::from(m.bmax[2]) <= 1, "{}: centred in Z", m.name);
        // Every part of the sample models is convex around a point a quarter of the way up.
        let c = [0.0, (f64::from(m.bmax[1]) / 4.0), 0.0];
        for f in &m.faces {
            let centroid: [f64; 3] = std::array::from_fn(|k| {
                f.v.iter().map(|&i| f64::from(m.verts[usize::from(i)][k])).sum::<f64>() / 3.0
            });
            let d: f64 = (0..3).map(|k| (centroid[k] - c[k]) * f64::from(f.n[k])).sum();
            assert!(d > 0.0, "{}: face {:?} points inward", m.name, f);
            assert_eq!(f.flags & FACE_HORIZONTAL != 0, f.n[1].abs() == 127, "{}", m.name);
        }
    }
    let player = &g.meshes[usize::from(prefab(&g, "player").mesh_full)];
    assert_eq!(player.bmax, [64, 456, 31]); // 0.25, 1.78, 0.12 m in 8.8
}

/// The props whose origin is where the game places them (not their bottom centre).
const PROPS: [&str; 5] = ["corpse", "pistol", "rifle", "impact", "streetlamp"];

/// Sizes, origins and LODs of those props.
#[test]
fn props_have_their_size_pivot_and_lod() {
    let g = sample().game;
    // (name, bmin, bmax) in 8.8 metres: the extents put the pivot where the game needs it.
    let expect: [(&str, [i16; 3], [i16; 3]); 5] = [
        // 0.5 x 0.35 x 1.8 m, feet end at the origin, head at z = -1.8.
        ("corpse", [-64, 0, -461], [64, 90, 0]),
        // 0.08 x 0.15 x 0.25 m, grip at the origin 0.05 m from the back, barrel to -Z.
        ("pistol", [-10, -19, -51], [10, 19, 13]),
        // 0.08 x 0.18 x 0.9 m, grip 0.3 m from the back.
        ("rifle", [-10, -23, -154], [10, 23, 77]),
        // 0.15 m cube centred on the origin.
        ("impact", [-19, -19, -19], [19, 19, 19]),
        // 0.3 m wide head, 4.46 m pole at the origin, arm to z = -1.5.
        ("streetlamp", [-38, 0, -384], [38, 1142, 15]),
    ];
    for (name, bmin, bmax) in expect {
        let m = &g.meshes[usize::from(prefab(&g, name).mesh_full)];
        assert_eq!((m.bmin, m.bmax), (bmin, bmax), "{name}");
        assert_eq!(prefab(&g, name).lod_dist[2], 26 << 16, "{name}: last LOD at the draw distance");
    }
    // The single-box props are convex around their centre: every face points outward.
    for name in ["corpse", "pistol", "rifle", "impact"] {
        let m = &g.meshes[usize::from(prefab(&g, name).mesh_full)];
        let c: [f64; 3] =
            std::array::from_fn(|k| (f64::from(m.bmin[k]) + f64::from(m.bmax[k])) / 2.0);
        for f in &m.faces {
            let centroid: [f64; 3] = std::array::from_fn(|k| {
                f.v.iter().map(|&i| f64::from(m.verts[usize::from(i)][k])).sum::<f64>() / 3.0
            });
            let d: f64 = (0..3).map(|k| (centroid[k] - c[k]) * f64::from(f.n[k])).sum();
            assert!(d > 0.0, "{name}: face {f:?} points inward");
        }
    }
    let mesh = |name: &str| &g.meshes[usize::from(prefab(&g, name).mesh_full)];
    let unlit = |m: &tinyengine_compiler::ir::IrMesh| {
        m.faces
            .iter()
            .filter(|f| g.materials[usize::from(f.material)].flags & MAT_UNLIT != 0)
            .count()
    };
    // The corpse's head end has its own colour: 8 of its 16 triangles (top, sides, end).
    let corpse = mesh("corpse");
    assert_eq!(corpse.faces.len(), 16);
    let head = corpse.faces.iter().filter(|f| f.material != corpse.faces[0].material).count();
    assert_eq!(head, 8);
    assert!(prefab(&g, "corpse").mesh_box.is_none());
    // Unlit materials: the whole impact, and the lamp head's sides and bottom.
    assert_eq!(unlit(mesh("impact")), 12);
    assert_eq!(unlit(mesh("streetlamp")), 10);
    assert_eq!(mesh("streetlamp").faces.len(), 32);
    // The lamp's far mesh is the authored far_mesh, inside the full bounds, up to 26 m.
    let lamp = prefab(&g, "streetlamp");
    let far = &g.meshes[usize::from(lamp.mesh_box.expect("far_mesh"))];
    assert_eq!(far.faces.len(), 16);
    assert_eq!(unlit(far), 4);
    assert_eq!(lamp.lod_dist, [10 << 16, 26 << 16, 26 << 16]);
}

/// An authored `far_mesh` must fit in the full mesh's bounds; `"none"` is its only keyword.
#[test]
fn far_mesh_is_checked() {
    let lamp = "objects/streetlamp.object.json";
    let e = error(sample_edited(lamp, |v| v["far_mesh"]["vertices"][0] = json!([-3, 0, 0])));
    assert!(e.contains("far_mesh goes outside"), "{e}");
    let e = error(sample_edited(lamp, |v| v["far_mesh"] = json!("box")));
    assert!(e.contains("the only keyword is \"none\""), "{e}");
    // "none": no far mesh at all.
    let c = sample_edited(lamp, |v| v["far_mesh"] = json!("none")).unwrap();
    assert!(prefab(&c.game, "streetlamp").mesh_box.is_none());
}

#[test]
fn objects_are_checked() {
    let car = |f: fn(&mut Value)| error(sample_edited("objects/car.object.json", f));
    let e = car(|v| v["meshes"][0]["faces"][0]["material"] = json!("chrome"));
    assert!(e.contains("there is no material \"chrome\""), "{e}");
    let e = car(|v| v["meshes"][0]["faces"][0]["material"] = json!("road"));
    assert!(e.contains("is textured, the face needs \"uv\""), "{e}");
    let e = car(|v| v["meshes"][0]["faces"][0]["v"] = json!([0, 1, 99]));
    assert!(e.contains("vertex 99 does not exist"), "{e}");
    for (vol, why) in [
        (
            json!({ "role": "wall", "base": [[0, 0], [1, 0], [0, 1]], "bottom": 0, "top": 1 }),
            "role",
        ),
        (json!({ "role": "zone", "base": [[0, 0], [1, 0], [0, 1]], "bottom": 0, "top": 1 }), "tag"),
        (
            json!({ "role": "solid", "base": [[0, 0], [1, 0], [0, 1]], "bottom": 0, "top": 1 }),
            "material",
        ),
        (
            json!({ "role": "collision", "base": [[0, 0], [2, 0], [1, 0.2], [2, 2], [0, 2]],
                 "bottom": 0, "top": 1 }),
            "convex",
        ),
        (
            json!({ "role": "collision", "base": [[0, 0], [1, 0], [0, 1]], "bottom": 2, "top": 1 }),
            "below",
        ),
        (
            json!({ "role": "collision", "base": [[0, 0], [1, 0], [1, 1], [0, 1]], "bottom": 0,
                 "top": [1, 1, 2, 1] }),
            "one plane",
        ),
        (json!({ "role": "collision", "base": [[0, 0], [1, 0]], "bottom": 0, "top": 1 }), "3 to 8"),
    ] {
        let e = error(sample_edited("objects/car.object.json", |v| v["volumes"] = json!([vol])));
        assert!(e.contains(why), "{why}: {e}");
    }
    let e = car(|v| v["colour"] = json!("#ffffff"));
    assert!(e.contains("unknown field"), "{e}");
    let e = car(|v| v["lod"] = json!([10, 5, 26]));
    assert!(e.contains("lod must be"), "{e}");
    let e = car(|v| v["version"] = json!(2));
    assert!(e.contains("\"version\" 2 is not supported"), "{e}");
}

/// A double-sided face is drawn from both sides: its triangles again, reversed.
#[test]
fn double_sided_faces_get_their_back() {
    let ramp = "objects/ramp.object.json";
    let c = sample_edited(ramp, |v| v["meshes"][0]["faces"][0]["double_sided"] = json!(true));
    let g = c.unwrap().game;
    let m = &g.meshes[usize::from(prefab(&g, "ramp").mesh_full)];
    let before = sample().game;
    let m0 = &before.meshes[usize::from(prefab(&before, "ramp").mesh_full)];
    let n = m.faces.len() - m0.faces.len();
    assert!(n == 1 || n == 2, "{n} extra triangles");
    // The back triangles follow the front ones of the same face, with opposite normals.
    assert_eq!(m.faces[n].n.map(|c| -c), m.faces[0].n);
}

/// A solid volume is drawn (its faces join the object's mesh) and blocks; a detail volume is
/// only drawn.
#[test]
fn drawn_volumes_join_the_mesh() {
    let before = sample().game;
    let ramp = |g: &IrGame| g.meshes[usize::from(prefab(g, "ramp").mesh_full)].faces.len();
    let c = sample_edited("objects/ramp.object.json", |v| {
        v["volumes"] = json!([
            { "role": "solid", "base": [[-1, -1], [1, -1], [1, 1], [-1, 1]], "bottom": 0,
              "top": 1, "material": { "top": "sidewalk", "sides": "ramp", "bottom": "none" } },
            { "role": "detail", "base": [[0, 0], [0.5, 0], [0, 0.5]], "bottom": 2, "top": 2.5,
              "material": "ramp" },
        ])
    })
    .unwrap();
    let g = c.game;
    // Box: 2 top + 8 side triangles; prism: 1 top + 6 sides + 1 bottom.
    assert_eq!(ramp(&g), ramp(&before) + 10 + 8);
    let m = &g.meshes[usize::from(prefab(&g, "ramp").mesh_full)];
    assert!(m.has_uvs, "the sidewalk top is textured");
    // Only the solid one reaches the engine, once per ramp instance.
    assert_eq!(
        g.start().map.volumes.len(),
        5 + 1 + 1 + 3,
        "buildings, the door's zone, the ramp, entities"
    );
}

/// The test project compiles two scenes: the map and the room, whose doors lead to each other.
#[test]
fn the_test_project_has_a_map_and_a_room() {
    let c = sample();
    let g = &c.game;
    let names: Vec<&str> = g.scenes.iter().map(|s| s.name.as_str()).collect();
    assert_eq!(names, ["test", "test_room"]);
    assert_eq!(g.start, 0);
    let room = &g.scenes[1];
    assert_eq!(room.camera_dist, 3 << 16);
    assert_eq!(room.spawn.pos, [16 << 16, 1 << 14, 18 << 16]);
    // The room has no fog: it shares the map's shade LUT.
    assert_eq!((g.luts.len(), room.lut), (1, 0));
    // Its door leads to the map's spawn "from_room" (index 0 of "from_room", "start").
    let keys = |name: &str| {
        let e = g.logic.ents.iter().find(|e| e.name == name).unwrap();
        g.logic.keys[usize::from(e.first_key)..][..3].to_vec()
    };
    assert_eq!(keys("test_room_door_out"), [0, 0, 1]); // scene test, spawn from_room, use
    assert_eq!(keys("test_door_room"), [1, 0, 1]); // scene test_room, spawn start, use
    let h = emit_c::emit_data_h(g).unwrap();
    for needle in [
        "#define DATA_SCENE_TEST_ROOM 1",
        "#define DATA_SPAWN_TEST_FROM_ROOM 0",
        "#define DATA_TAG_DOOR 1",
        "#define DATA_INSTANCE_TEST_ROOM_DOOR_OUT 0",
        "extern const e_game_data g_scene_test_room;",
    ] {
        assert!(h.contains(needle), "data.h lacks {needle:?}");
    }
    let data_c = emit_c::emit_data_c(g);
    assert!(
        data_c
            .contains("const e_game_data *const g_scenes[2] = {&g_game_data, &g_scene_test_room};")
    );
    assert!(data_c.contains("static const e_cell s_test_room_cells[256]"));
}

/// A scene with another fog colour gets its own shade LUT.
#[test]
fn each_fog_colour_has_its_shade_lut() {
    let (_d, tmp) = copy_assets();
    edit(&tmp.join("scenes/test_room.scene.json"), |v| {
        v["environment"]["fog"] = json!({ "start": 2, "end": 10, "color": "#ff0000" })
    });
    let c = compile_with(&tmp, &small()).unwrap();
    assert_eq!(c.game.luts.len(), 2);
    assert_eq!(c.game.scenes[1].lut, 1);
    let data_c = emit_c::emit_data_c(&c.game);
    assert!(data_c.contains("static const e_palette s_palettes1[1]"));
    assert!(data_c.contains(".palettes=s_palettes1"));
}

/// The limbed player: 6 parts with their meshes around their joints, parents first, and
/// three looping animations.
#[test]
fn the_player_is_a_limbed_character() {
    let g = sample().game;
    let ch = prefab(&g, "player").character.as_ref().unwrap();
    let names: Vec<&str> = ch.parts.iter().map(|p| p.name.as_str()).collect();
    assert_eq!(names, ["torso", "head", "arm_l", "arm_r", "leg_l", "leg_r"]);
    assert_eq!(ch.parts[0].parent, 255);
    assert!(ch.parts[1..].iter().all(|p| p.parent == 0));
    // The torso's joint is the hips (0.8 m); the head's is 0.65 m above it.
    assert_eq!(ch.parts[0].joint, [0, 205, 0]);
    assert_eq!(ch.parts[1].joint, [0, 166, 0]);
    // The right arm hangs from its shoulder: its mesh is below its joint.
    let arm = &g.meshes[usize::from(ch.parts[3].mesh)];
    assert!(arm.bmax[1] <= 8 && arm.bmin[1] < -140, "{:?} {:?}", arm.bmin, arm.bmax);
    let anims: Vec<(&str, usize, bool)> =
        ch.anims.iter().map(|a| (a.name.as_str(), a.times.len(), a.looping)).collect();
    assert_eq!(anims, [("idle", 2, true), ("walk", 2, true), ("run", 2, true)]);
    // walk, key 0: left leg 25 degrees forward (pitch), right leg back.
    let walk = &ch.anims[1];
    assert_eq!(walk.angles[4 * 3], degrees_to_angle(25.0));
    assert_eq!(walk.angles[5 * 3], degrees_to_angle(-25.0));
    assert_eq!(walk.times, [0, 400]);
    let h = emit_c::emit_data_h(&g).unwrap();
    assert!(h.contains("#define DATA_ANIM_PLAYER_WALK 1"));
    assert!(emit_c::emit_data_c(&g).contains(".character=&s_char"));
}

/// The player's impostor: 8 directions, 5 stored (mirror), 6 frames in a 128 x 128 atlas
/// with transparent texels, drawn unlit.
#[test]
fn the_player_has_sprite_impostors() {
    let g = sample().game;
    let im = prefab(&g, "player").impostor.as_ref().unwrap();
    assert_eq!((im.ndirs, im.mirror, im.sprite_w, im.sprite_h, im.cols), (8, true, 16, 32, 8));
    // Sorted by animation (idle 0, walk 1, run 2) then time.
    assert_eq!(im.frames, [(0, 0), (1, 0), (1, 267), (1, 533), (2, 0), (2, 250)]);
    let m = &g.materials[usize::from(im.material)];
    assert_eq!(m.flags & MAT_UNLIT, MAT_UNLIT);
    let tinyengine_compiler::ir::MaterialKind::Texture(t) = m.kind else { panic!("flat") };
    let atlas = &g.textures[t];
    assert_eq!((atlas.width, atlas.height), (128, 128));
    assert!(atlas.has_alpha);
    // 30 sprites, each with some opaque texels; the last two cells of row 3 are empty.
    let cell_opaque = |c: usize| {
        let (x0, y0) = ((c % 8) * 16, (c / 8) * 32);
        (0..32)
            .flat_map(|y| (0..16).map(move |x| (x, y)))
            .filter(|&(x, y)| atlas.rgba[(y0 + y) * 128 + x0 + x][3] >= 128)
            .count()
    };
    for c in 0..30 {
        assert!(cell_opaque(c) > 20, "sprite {c} is almost empty");
    }
    assert_eq!(cell_opaque(30) + cell_opaque(31), 0);
    // A quad wide enough for any pose seen from any side, the height of the character.
    assert!((1.0..1.5).contains(&(f64::from(im.width) / 65536.0)));
    assert!((f64::from(im.height) / 65536.0 - 1.78).abs() < 0.02);
}

/// Any object may have sprites, without a character: they show its full mesh at rest. The
/// car goes from its 3D model straight to them.
#[test]
fn any_object_may_have_sprites() {
    let g = sample().game;
    let p = prefab(&g, "car");
    assert!(p.character.is_none() && p.mesh_box.is_none());
    let im = p.impostor.as_ref().unwrap();
    assert_eq!((im.ndirs, im.mirror, im.sprite_w, im.sprite_h, im.cols), (16, true, 32, 16, 4));
    assert_eq!(im.frames, [(255, 0)]);
    // As wide as the car seen from a corner, as high as the car.
    assert!((f64::from(im.width) / 65536.0 - 2.0 * 0.9f64.hypot(2.1)).abs() < 0.01);
    assert!((f64::from(im.height) / 65536.0 - 1.4).abs() < 0.01);
    assert!(emit_c::emit_data_c(&g).contains(".impostor=&s_imp"));
    // With a far level (lod[0] < lod[1]) the generated box comes back, before the sprites.
    let car = "objects/car.object.json";
    let far = sample_edited(car, |v| v["lod"] = json!([14, 20, 26])).unwrap();
    assert!(prefab(&far.game, "car").mesh_box.is_some());
    let e = error(sample_edited(car, |v| {
        v["impostor"] = json!({ "frames": [{ "animation": "walk" }] })
    }));
    assert!(e.contains("only a character has animations"), "{e}");
}

/// A character's skeleton and animations are checked.
#[test]
fn characters_are_checked() {
    let player = "objects/player.object.json";
    for (f, why) in [
        (
            json!({ "parts": [{ "name": "a", "parent": "b", "joint": [0, 0, 0], "mesh": "torso" }] }),
            "listed before",
        ),
        (json!({ "parts": [{ "name": "a", "joint": [0, 0, 0], "mesh": "nope" }] }), "not in"),
        (
            json!({ "parts": [{ "name": "a", "joint": [0, 0, 0], "mesh": "torso" }] }),
            "belongs to no part",
        ),
    ] {
        let e = error(sample_edited(player, |v| v["character"] = f.clone()));
        assert!(e.contains(why), "{why}: {e}");
    }
    let e = error(sample_edited(player, |v| {
        v["character"]["animations"][1]["keys"][1]["t"] = json!(0.0)
    }));
    assert!(e.contains("key times must increase"), "{e}");
    let e = error(sample_edited(player, |v| {
        v["character"]["animations"][1]["keys"][0]["angles"]["tail"] = json!([1, 0, 0])
    }));
    assert!(e.contains("no part is named \"tail\""), "{e}");
    let e = error(sample_edited(player, |v| v["impostor"]["directions"] = json!(5)));
    assert!(e.contains("4, 8 or 16"), "{e}");
    let e = error(sample_edited(player, |v| v["impostor"]["size"] = json!([16, 24])));
    assert!(e.contains("powers of two"), "{e}");
    let e =
        error(sample_edited(player, |v| v["impostor"]["frames"][0]["animation"] = json!("dance")));
    assert!(e.contains("no animation is named \"dance\""), "{e}");
    // 9 frames x 5 directions do not fit in a 128 x 128 atlas of 16 x 32 sprites.
    let e = error(sample_edited(player, |v| {
        v["impostor"]["frames"] = json!([{}, {}, {}, {}, {}, {}, {}, {}, {}])
    }));
    assert!(e.contains("do not fit"), "{e}");
}

/// Another start: same objects and materials.
#[test]
fn another_start_changes_neither_the_objects_nor_the_materials() {
    let (small, city) = (sample(), compile(&assets()).unwrap());
    assert_eq!(small.project.start, "test");
    assert_eq!(city.project.start, "city");
    let names = |c: &Compiled| c.game.prefabs.iter().map(|p| p.name.clone()).collect::<Vec<_>>();
    assert_eq!(names(&small), names(&city));
    let grounds = |c: &Compiled| c.game.grounds.iter().map(|g| g.material).collect::<Vec<_>>();
    assert_eq!(grounds(&small), grounds(&city));
}

#[test]
fn unused_materials_are_reported() {
    let (_d, tmp) = copy_assets();
    let gold = json!({ "format": "tinyengine.material", "version": 1, "color": "#ffd700" });
    std::fs::write(tmp.join("materials/gold.material.json"), gold.to_string()).unwrap();
    let c = compile_with(&tmp, &small()).unwrap();
    assert_eq!(c.warnings, ["material \"gold\" is not used; not emitted"]);
}

#[test]
fn sample_map_has_roads_sidewalks_buildings_and_a_ramp() {
    let g = sample().game;
    let m = &g.start().map;
    let cell = |x, z| m.cell(x, z).unwrap();
    let road = g.grounds[0].material;
    let sidewalk = g.grounds[1].material;
    // Road crossing at height 0, sidewalks one 0.25 m step up.
    assert_eq!((cell(15, 3).height, cell(15, 3).ground), (0, road));
    assert_eq!((cell(12, 3).height, cell(12, 3).ground), (1, sidewalk));
    // Pedestrians walk on the sidewalk, and cross before the junction.
    assert_eq!((cell(12, 3).flags, cell(15, 3).flags), (CELL_WALK, 0));
    assert_eq!(cell(15, 13).flags, CELL_WALK | CELL_CROSSING);
    // A building footprint: ground level, not drawn; the walls are the building's collision
    // volume, 9 m above the kerb (X 8-16, Z 8-16 m).
    assert_eq!((cell(5, 5).height, cell(5, 5).flags), (1, 0x04));
    let wall = g.start().map.volumes.iter().find(|v| v.pts.contains(&[8 << 16, 8 << 16])).unwrap();
    assert_eq!((wall.top.h0, wall.bottom.h0), (37 << 14, 1 << 14));
    assert_eq!(g.start().map.volumes.len(), 9, "the buildings, the door, the crate, the two zones");
    // Ramp: sloped cells rising east from the kerb (0.25 m) to the 2.25 m platform, not
    // drawn (the ramp object covers them); `height` is the highest corner.
    let ramp: Vec<u8> = (21..=25).map(|x| cell(x, 24).height).collect();
    assert_eq!(ramp, [4, 6, 8, 9, 9]);
    assert_eq!(cell(22, 25).flags, 0x14);
    let edges: Vec<[u8; 4]> = (21..=24).map(|x| m.slope(x, 24).unwrap().h).collect();
    assert_eq!(edges, [[1, 4, 1, 4], [4, 6, 4, 6], [6, 8, 6, 8], [8, 9, 8, 9]]);
    assert!(m.slope(25, 24).is_none());
    // Instances: 6, the door to the room and the crate, each in the chunk holding its position.
    let n: usize = m.chunks.iter().map(|c| c.instances.len()).sum();
    assert_eq!(n, 8);
    let r = &m.chunks[3].instances[1];
    let ramp = OBJECTS.iter().position(|&o| o == "ramp").unwrap() as u16;
    assert_eq!((r.prefab, r.x, r.y, r.z), (ramp, 14 * 256, 64, 18 * 256));
    // Spawn on the road, facing south.
    assert_eq!(g.start().spawn.pos, [31 << 16, 0, 24 << 16]);
    assert_eq!(g.start().spawn.yaw, 0x8000);
}

#[test]
fn emitted_c_matches_the_contract_shape() {
    let g = sample().game;
    let c = emit_c::emit_data_c(&g);
    for needle in [
        "#include \"data.h\"",
        "static const e_palette s_palettes[1]",
        "static const uint16_t s_shade_rows[128]",
        "static const uint16_t s_pvs[128]",
        "const e_game_data g_game_data = {",
        ".version=E_ASSETS_VERSION",
        ".impostor_texture=E_NO_TEXTURE",
        ".packed=NULL,.pvs=&s_pvs[0]",
    ] {
        assert!(c.contains(needle), "data.c lacks {needle:?}");
    }
    let h = emit_c::emit_data_h(&g).unwrap();
    assert!(h.contains("#define DATA_PREFAB_BLOCK_LONG 0"));
    assert!(h.contains("#define DATA_PLAYER_PREFAB 11"));
    assert!(h.contains("extern const e_game_data g_game_data;"));
}

#[test]
fn exceeded_budgets_fail_with_every_reason() {
    let g = sample().game;
    let ok = report::Limits {
        flash_bytes: 512 * 1024,
        max_tris_per_object: 256,
        max_verts_per_object: 512,
    };
    report::check(&g, &ok).unwrap();
    let tight = report::Limits {
        flash_bytes: 16 * 1024,
        max_tris_per_object: 10,
        max_verts_per_object: 512,
    };
    let err = report::check(&g, &tight).unwrap_err().to_string();
    assert!(err.contains("flash budget exceeded"), "{err}");
    assert!(err.contains("object \"building_a\": 20 triangles > max_tris_per_object 10"), "{err}");
    assert!(err.contains("object \"player\": 64 triangles"), "{err}");
    assert!(!err.contains("\"building_b\""), "{err}");
}

#[test]
fn city_compiles_with_a_pvs() {
    let c = compile(&assets()).expect("the city compiles");
    assert!(c.warnings.is_empty(), "{:?}", c.warnings);
    let g = &c.game;
    assert_eq!((g.start().map.cw, g.start().map.ch), (8, 8));
    // Same prefabs and grounds as the small map, so the same data.h macros.
    assert_eq!(g.prefabs.len(), 16);
    assert_eq!(g.player_prefab, 11);
    // 32 masks per chunk; every mask holds its own chunk, and the PVS culls something.
    let n = PVS_MASKS;
    for ch in &g.start().map.chunks {
        assert_eq!(ch.pvs.len(), n);
        assert!(ch.pvs.iter().all(|&m| m & (1 << 4) != 0));
    }
    for l in 0..2 {
        assert!(c.pvs[0].visible[l] * 10 < c.pvs[0].candidates[l] * 9, "{:?}", c.pvs);
    }
    // The low eyes see no more than the high ones.
    assert!(c.pvs[0].visible[0] <= c.pvs[0].visible[1]);
    // The packed LUT is far below the 32 KB of a full 8 x 8 x 256 table.
    let lut = &g.luts[0].lut;
    assert_eq!(lut.ncolors, g.palette_used);
    assert!(lut.shade.len() * 2 < 24 * 1024);
    // Flash: well within the budget.
    let total = emit_c::sizes(g).total();
    assert!(total < 256 * 1024, "{total} bytes"); // of the 5 MB budget
}

// ---------------------------------------------------------------------------------------------
// Road graph.
// ---------------------------------------------------------------------------------------------

/// Is the point (road position units, 1/16 m) on a cell of the `road` ground?
fn on_road(g: &IrGame, x: i64, z: i64) -> bool {
    let road = g.grounds.iter().find(|gr| gr.name == "road").unwrap().material;
    let cell = 2 * ROAD_POS_ONE;
    g.start().map.cell(x.div_euclid(cell), z.div_euclid(cell)).is_some_and(|c| c.ground == road)
}

/// Every point of the segment a-b, every 1/16 m, is on a road cell.
fn segment_on_road(g: &IrGame, a: (i64, i64), b: (i64, i64)) -> Result<(), (i64, i64)> {
    let n = (b.0 - a.0).abs().max((b.1 - a.1).abs()).max(1);
    for i in 0..=n {
        let p = (a.0 + (b.0 - a.0) * i / n, a.1 + (b.1 - a.1) * i / n);
        if !on_road(g, p.0, p.1) {
            return Err(p);
        }
    }
    Ok(())
}

/// The invariants of a road graph: indices, sorted outgoing lanes, right-hand offsets, every
/// lane and every junction crossing on road cells, an exit at every node.
fn check_road_graph(g: &IrGame) {
    let r = &g.start().roads;
    assert!(!r.nodes.is_empty());
    for (i, n) in r.nodes.iter().enumerate() {
        assert!(n.nout >= 1, "node {i} has no exit");
        assert_eq!(n.nout == 1, n.flags & NODE_DEAD_END != 0, "node {i}");
        for k in r.out_lanes(i) {
            assert_eq!(usize::from(r.lanes[k].from), i);
        }
        assert!(on_road(g, n.x.into(), n.z.into()), "node {i} is off the road");
    }
    let total: usize = r.nodes.iter().map(|n| usize::from(n.nout)).sum();
    assert_eq!(total, r.lanes.len());
    let one = 1i64 << ROAD_DIR_SHIFT;
    for (i, l) in r.lanes.iter().enumerate() {
        let a = (i64::from(l.x0), i64::from(l.z0));
        let b = (i64::from(l.x1), i64::from(l.z1));
        segment_on_road(g, a, b).unwrap_or_else(|p| panic!("lane {i} leaves the road at {p:?}"));
        // Direction, length and heading agree (forward is (-sin, -cos) of the heading).
        let len = (b.0 - a.0).abs() + (b.1 - a.1).abs(); // axis-aligned lanes
        assert_eq!(i64::from(l.length), len, "lane {i}");
        assert_eq!(
            (i64::from(l.dx) * len, i64::from(l.dz) * len),
            ((b.0 - a.0) * one, (b.1 - a.1) * one),
            "lane {i}"
        );
        let h = f64::from(l.heading) / 65536.0 * std::f64::consts::TAU;
        assert!((-h.sin() - f64::from(l.dx) / one as f64).abs() < 1e-6, "lane {i}");
        assert!((-h.cos() - f64::from(l.dz) / one as f64).abs() < 1e-6, "lane {i}");
        // The reverse lane: same segment, other way, a lane width to the left.
        let rv = &r.lanes[usize::from(l.reverse)];
        assert_eq!(usize::from(rv.reverse), i);
        assert_eq!((rv.from, rv.to), (l.to, l.from));
        let (rx, rz) = (-i64::from(l.dz), i64::from(l.dx)); // right of the direction, Q14
        let off = (a.0 - i64::from(rv.x1), a.1 - i64::from(rv.z1));
        assert_eq!(
            (off.0 * one, off.1 * one),
            (rx * i64::from(l.width), rz * i64::from(l.width)),
            "lane {i} is not on the right of its road"
        );
        // Every exit is reachable through the end node on road cells.
        let exits = r.exits(i);
        assert!(!exits.is_empty());
        for &e in exits {
            let s = &r.lanes[usize::from(e)];
            segment_on_road(g, b, (i64::from(s.x0), i64::from(s.z0)))
                .unwrap_or_else(|p| panic!("lane {i} -> {e} leaves the road at {p:?}"));
        }
    }
}

#[test]
fn sample_road_graph_is_a_cross() {
    let g = sample().game;
    check_road_graph(&g);
    let r = &g.start().roads;
    assert_eq!((r.nodes.len(), r.lanes.len(), r.dead_ends()), (5, 8, 4));
    assert_eq!(r.components.len(), 1);
    // The junction of the crossing: cells 14-17 both ways, centre (32, 32) m.
    let j = &r.nodes[2];
    assert_eq!((j.x, j.z, j.nout, j.flags), (512, 512, 4, NODE_JUNCTION));
    let h = emit_c::emit_data_h(&g).unwrap();
    assert!(h.contains("#define DATA_PREFAB_PEDESTRIAN 9"), "{h}");
    assert!(h.contains("#define DATA_PREFAB_CAR 5"), "{h}");
    assert!(h.contains("#define DATA_GROUND_SIDEWALK 1"), "{h}");
    assert!(h.contains("#define DATA_ROAD_LANE_COUNT 8"), "{h}");
}

#[test]
fn city_road_graph_is_connected_and_stays_on_the_roads() {
    let c = compile(&assets()).unwrap();
    let g = &c.game;
    check_road_graph(g);
    let r = &g.start().roads;
    assert_eq!(r.components.len(), 1, "{}", report::roads_line(r));
    // Every road cell of the city lies in a node area or within a lane width of a lane.
    let road = g.grounds[0].material;
    for z in 0..128i64 {
        for x in 0..128i64 {
            if g.start().map.cell(x, z).unwrap().ground != road {
                continue;
            }
            let (px, pz) = (x * 32 + 16, z * 32 + 16);
            let in_node = r.nodes.iter().any(|n| {
                (px - i64::from(n.x)).abs() <= i64::from(n.radius)
                    && (pz - i64::from(n.z)).abs() <= i64::from(n.radius)
            });
            let near_lane = r.lanes.iter().any(|l| {
                let (x0, x1) = (i64::from(l.x0.min(l.x1)), i64::from(l.x0.max(l.x1)));
                let (z0, z1) = (i64::from(l.z0.min(l.z1)), i64::from(l.z0.max(l.z1)));
                let w = i64::from(l.width);
                px >= x0 - w && px <= x1 + w && pz >= z0 - w && pz <= z1 + w
            });
            assert!(in_node || near_lane, "road cell ({x}, {z}) is covered by no lane or node");
        }
    }
    assert!(report::roads_line(r).contains("connected"));
    assert!(emit_c::sizes(g).roads > 0);
}

#[test]
fn a_scene_without_the_files_has_no_traffic_and_no_pavement() {
    let (_d, tmp) = copy_assets();
    for f in ["traffic.bin", "walk.pgm"] {
        std::fs::remove_file(tmp.join(format!("scenes/test.scene.{f}"))).unwrap();
    }
    let c = compile_with(&tmp, &small()).unwrap();
    assert!(c.game.start().roads.nodes.is_empty());
    let walk = |c: &tinyengine_compiler::ir::IrCell| c.flags & CELL_WALK != 0;
    assert!(!c.game.start().map.chunks.iter().flat_map(|c| &c.cells).any(walk));
    let data_c = emit_c::emit_data_c(&c.game);
    assert!(data_c.contains(".roads=NULL"));
    assert!(!data_c.contains("s_road_nodes"));
}

#[test]
fn materials_have_no_meaning_for_the_traffic() {
    let (_d, tmp) = copy_assets();
    for (old, new) in [("road", "asphalt"), ("sidewalk", "paving")] {
        let file = |name| tmp.join(format!("materials/{name}.material.json"));
        std::fs::copy(file(old), file(new)).unwrap();
    }
    for s in ["test", "city"] {
        edit(&tmp.join(format!("scenes/{s}.scene.json")), |v| {
            v["terrain"]["materials"][0] = json!("asphalt");
            v["terrain"]["materials"][1] = json!("paving");
        });
    }
    let (a, b) = (compile_with(&tmp, &small()).unwrap(), sample());
    assert_eq!(a.game.start().roads.lanes, b.game.start().roads.lanes);
}

#[test]
fn fog_defaults_to_12_26_and_the_sky() {
    let g = sample().game;
    assert_eq!(g.start().fog_start, 12 << 16);
    assert_eq!(g.start().fog_end, 26 << 16);
    assert_eq!(g.start().fog_color, g.start().sky);
}

#[test]
fn fog_is_configurable() {
    let c = sample_with(|v| {
        v["environment"]["fog"] = json!({ "start": 4.0, "end": 18.5, "color": "#ff0000" })
    })
    .unwrap();
    assert_eq!(c.game.start().fog_start, 4 << 16);
    assert_eq!(c.game.start().fog_end, (37 << 16) / 2);
    // The last fog level of the shade LUT is the fog colour, not the sky.
    let lut = &c.game.luts[0].lut;
    let red = c.game.start().fog_color.to_rgb565();
    assert_eq!(red, 0xF800);
    assert!(lut.row(15, 0).iter().all(|&p| p == red));
    assert!(lut.row(15, 7).iter().all(|&p| p == red));
    let data_c = emit_c::emit_data_c(&c.game);
    assert!(data_c.contains(".fog_start=262144"), "{}", &data_c[data_c.len() - 600..]);
    assert!(data_c.contains(".fog_color=0xF800"));
}

#[test]
fn fog_can_be_turned_off() {
    let c = sample_with(|v| v["environment"]["fog"] = json!({ "enabled": false })).unwrap();
    assert_eq!(c.game.start().fog_start, 26 << 16);
    assert_eq!(c.game.start().fog_end, 26 << 16);
}

#[test]
fn fog_rejects_a_bad_range() {
    for bad in [json!({ "start": 20, "end": 10 }), json!({ "end": 30 }), json!({ "start": -1 })] {
        let e = error(sample_with(|v| v["environment"]["fog"] = bad.clone()));
        assert!(e.contains("fog"), "{bad}: {e}");
    }
}

// ---------------------------------------------------------------------------------------------
// Street lamps of the city.
// ---------------------------------------------------------------------------------------------

/// In the compiled city, every street lamp stands on a sidewalk cell, and the end of its arm
/// (1.3 m along the model's -Z, turned by the instance yaw like the engine does) is on a road
/// cell outside every junction of the road graph (2 m margin; dead-end U-turn squares do not
/// count): lamps are on straight road, never in junction mouths or crossings. The small test
/// map has none.
#[test]
fn city_lamps_hang_over_straight_road() {
    let g = compile(&assets()).unwrap().game;
    let lamp = g.prefabs.iter().position(|p| p.name == "streetlamp").unwrap() as u16;
    let sidewalk = g.grounds.iter().find(|gr| gr.name == "sidewalk").unwrap().material;
    let mut n = 0;
    for (ci, ch) in g.start().map.chunks.iter().enumerate() {
        let (ox, oz) = (
            (ci % usize::from(g.start().map.cw)) as f64 * 32.0,
            (ci / usize::from(g.start().map.cw)) as f64 * 32.0,
        );
        for i in ch.instances.iter().filter(|i| i.prefab == lamp) {
            n += 1;
            let (x, z) = (ox + f64::from(i.x) / 256.0, oz + f64::from(i.z) / 256.0);
            let c = g.start().map.cell((x / 2.0) as i64, (z / 2.0) as i64).unwrap();
            assert_eq!((c.ground, c.flags), (sidewalk, CELL_WALK), "lamp at ({x}, {z})");
            assert_eq!(i.y, i16::from(c.height) * 64, "lamp at ({x}, {z}) on its cell");
            let (dx, dz) = tinyengine_compiler::ir::rotate_y(0.0, -1.3, i.yaw);
            let (tx, tz) = (x + dx, z + dz);
            let one = ROAD_POS_ONE as f64;
            assert!(on_road(&g, (tx * one) as i64, (tz * one) as i64), "lamp at ({x}, {z}): arm");
            for node in g.start().roads.nodes.iter().filter(|n| n.flags & NODE_JUNCTION != 0) {
                let (nx, nz) = (f64::from(node.x) / one, f64::from(node.z) / one);
                let r = f64::from(node.radius) / one + 2.0;
                let (hx, hz) = (r, r);
                assert!(
                    (tx - nx).abs() > hx || (tz - nz).abs() > hz,
                    "lamp at ({x}, {z}): arm over the junction at ({nx}, {nz})"
                );
            }
        }
    }
    assert!((100..300).contains(&n), "{n} lamps");
    let small = sample().game;
    assert!(small.start().map.chunks.iter().all(|c| c.instances.iter().all(|i| i.prefab != lamp)));
}

#[test]
fn the_font_and_the_texts_are_compiled_and_checked() {
    let c = sample();
    let font = c.game.font.as_ref().unwrap();
    assert_eq!((font.w, font.h, font.codes.len()), (6, 9, 145));
    assert!(['a', 'é', 'Ç', 'œ', '€', '’'].iter().all(|&ch| font.has(ch)));
    // `A` of the X11 6x9 font: its top row is the single pixel in the middle.
    let a = font.codes.binary_search(&u16::from(b'A')).unwrap();
    assert_eq!(font.rows[a * 9 + 1], 0x20);
    let names: Vec<&str> = c.game.texts.iter().map(|t| t.0.as_str()).collect();
    let rifle = names.iter().position(|n| *n == "weapon_rifle").unwrap() as i32;
    assert_eq!(names[..2], ["debug_fps", "hud_health"]);
    assert!(names.is_sorted());
    let h = tinyengine_compiler::emit_c::emit_data_h(&c.game).unwrap();
    assert!(h.contains("#define DATA_TEXT_HUD_HEALTH 1\n"));
    let data = tinyengine_compiler::emit_c::emit_data_c(&c.game);
    assert!(data.contains(".font=&s_font") && data.contains("\"Vie\", /* 1: hud_health */"));

    // A text with a character the font lacks, or too wide for the screen, is refused.
    let project = "project.json";
    let e = error(sample_edited(project, |p| p["texts"]["hud_health"] = json!("Vie ♥")));
    assert!(e.contains("text \"hud_health\"") && e.contains("U+2665"), "{e}");
    let e = error(sample_edited(project, |p| p["texts"]["long"] = json!("x".repeat(60))));
    assert!(e.contains("wider than the screen"), "{e}");
    let e = error(sample_edited(project, |p| {
        p.as_object_mut().unwrap().remove("font");
    }));
    assert!(e.contains("needs a `font`"), "{e}");
    // An instance prop can name a text.
    let c = sample_with(|s| s["entities"][0]["props"] = json!({ "label": "text:weapon_rifle" }))
        .unwrap();
    assert!(c.game.scenes.iter().any(|s| s.map.props.iter().any(|p| p.value == rifle)));
}

#[test]
fn cutscenes_are_compiled_for_the_compiled_scenes() {
    // The test project has the test map's cutscene only.
    let c = sample();
    let g = &c.game;
    assert_eq!(g.cutscenes.len(), 1);
    let talk = &g.cutscenes[0];
    assert_eq!(
        (talk.name.as_str(), g.scenes[usize::from(talk.scene)].name.as_str()),
        ("talk", "test")
    );
    assert_eq!(g.events, ["give_ammo"]);
    let names: Vec<&str> = talk.actors.iter().map(|a| a.name.as_str()).collect();
    assert_eq!(names, ["player", "van", "vendor"]);
    assert_eq!((talk.actors[0].flags, talk.actors[0].prefab), (1, g.player_prefab));
    // A `[x, z]` position stands on the terrain, at height 0 here.
    assert_eq!(talk.actors[0].keys[0].pos, [31 << 16, 0, 24 << 16]);
    // A key without `animation` keeps the one before; a car has none.
    assert_eq!(talk.actors[1].keys[1].anim, -1);
    assert_eq!(talk.camera.iter().map(|k| k.ease).collect::<Vec<_>>(), [0, 1, 2, 0]);
    assert_eq!(talk.subtitles[1].duration, 0);
    let h = emit_c::emit_data_h(g).unwrap();
    assert!(h.contains("#define DATA_CUTSCENE_TALK 0\n"));
    assert!(h.contains("#define DATA_EVENT_GIVE_AMMO 0\n"));

    let city = compile(&assets()).unwrap().game;
    assert_eq!(city.cutscenes.len(), 1);
}

#[test]
fn cutscenes_are_checked() {
    let talk = |f: fn(&mut Value)| error(sample_edited("cutscenes/talk.cutscene.json", f));
    let has = |e: String, what: &str| assert!(e.contains(what), "{what:?} not in: {e}");
    has(talk(|c| c["scene"] = json!("tset")), "there is no scene");
    has(talk(|c| c["duration"] = json!(0)), "duration");
    has(talk(|c| c["camera"][1]["t"] = json!(0.0)), "out of order");
    has(talk(|c| c["camera"][1]["ease"] = json!("bounce")), "ease");
    has(talk(|c| c["camera"][0]["target"] = json!([31, 30, 19])), "degrees up or down");
    has(talk(|c| c["camera"][0]["target"] = json!([31, 3, 18])), "same point");
    has(talk(|c| c["actors"]["player"]["object"] = json!("car")), "takes no `object`");
    has(talk(|c| c["actors"]["van"]["object"] = json!("bus")), "not an object");
    has(talk(|c| c["actors"]["van"]["keys"][0]["animation"] = json!("walk")), "no `character`");
    has(talk(|c| c["actors"]["vendor"]["keys"][0]["animation"] = json!("fly")), "no animation");
    has(talk(|c| c["actors"]["vendor"]["keys"] = json!([])), "at least one key");
    has(talk(|c| c["actors"]["vendor"]["keys"][0]["pos"] = json!([900, 3])), "outside the scene");
    has(talk(|c| c["events"][0]["t"] = json!(9.0)), "outside the cutscene");
    has(talk(|c| c["subtitles"][0]["wait"] = json!(true)), "exactly one of");
    has(talk(|c| c["subtitles"][0]["duration"] = json!(2.0)), "before the one before");
    has(talk(|c| c["subtitles"][0]["duration"] = json!(5.0)), "end by");
    has(talk(|c| c["subtitles"][0]["text"] = json!("mot ".repeat(40))), "at most 2");
    has(talk(|c| c["subtitles"][0]["text"] = json!("♥")), "U+2665");
    has(talk(|c| c["subtitles"][1]["speaker"] = json!("a\nb")), "speaker");
    has(
        talk(|c| {
            for i in 0..10 {
                c["actors"][format!("extra_{i}")] =
                    json!({ "object": "car", "keys": [{ "t": 0, "pos": [1, 1] }] });
            }
        }),
        "13 actors",
    );
}

/// A text parameter is written in place (or names a text of the project after `@`): it is
/// cut into lines, checked with the font, and numbered after the project's texts, once.
#[test]
fn texts_written_in_a_parameter_follow_the_project_texts() {
    let file = "gamestates/mission_01.gamestate.json";
    let send = |param: Option<&str>, delay: f64| {
        let mut a = json!({ "send": "ui/hud", "input": "Show", "delay": delay });
        if let Some(p) = param {
            a["param"] = json!(p);
        }
        a
    };
    let c = sample_edited(file, |g| {
        g["states"]["report"]["enter"] = json!([
            send(Some("Appelle Tony depuis la cabine, puis file au port avant la nuit."), 0.0),
            send(Some("@hud_health"), 1.0),
            send(Some("Appelle Tony depuis la cabine, puis file au port avant la nuit."), 2.0),
            send(None, 3.0),
        ]);
    })
    .unwrap();
    let texts = &c.game.texts;
    let named = texts.iter().filter(|t| !t.0.is_empty()).count();
    let health = texts.iter().position(|t| t.0 == "hud_health").unwrap() as i32;
    assert_eq!(texts.len(), named + 1);
    // Cut at a space to fit the box of a subtitle.
    assert_eq!(texts[named].1, "Appelle Tony depuis la cabine, puis file au port\navant la nuit.");
    let l = &c.game.logic;
    let hud = l.ents.iter().position(|e| e.name == "ui_hud").unwrap() as u16;
    let sent: Vec<i32> = l.actions.iter().filter(|a| a.target == hud).map(|a| a.value).collect();
    assert_eq!(sent, [named as i32, health, named as i32, -1]);
    let h = tinyengine_compiler::emit_c::emit_data_h(&c.game).unwrap();
    assert!(h.contains(&format!("#define DATA_TEXT_COUNT {}\n", named + 1)));
    assert_eq!(h.matches("#define DATA_TEXT_").count(), named + 1);

    for (param, expected) in
        [("Vie ♥", "U+2665"), ("@nope", "no text \"nope\""), (&*"mot ".repeat(40), "lines")]
    {
        let got = logic_error(file, |g| {
            g["states"]["report"]["enter"] = json!([send(Some(param), 0.0)]);
        });
        assert!(got.contains(expected), "{param}: {got}");
    }
}

/// A file of a copied assets dir edited by `f`, the test project's error.
fn logic_error(file: &str, f: impl FnOnce(&mut Value)) -> String {
    error(sample_edited(file, f))
}

#[test]
fn entities_and_gamestates_are_compiled() {
    let l = sample().game.logic;
    let ent = |n: &str| l.ents.iter().position(|e| e.name == n).unwrap();
    assert_eq!(l.ents[0].name, "player");
    // A loadgroup's entities are contiguous, its scenery included.
    let g = &l.groups[0];
    assert_eq!((g.name.as_str(), g.nents, g.start_loaded), ("test_mission_01", 4, false));
    for n in ["test_guard_1", "test_guard_2", "test_mission_crate", "test_deadline"] {
        let i = ent(n) as u16;
        assert!(i >= g.first_ent && i < g.first_ent + g.nents, "{n}");
        assert_eq!(l.ents[usize::from(i)].group, 0);
    }
    // `guard_*` became one message per guard, to the machine mission_01.
    let guard = &l.ents[ent("test_guard_2")];
    let rows = &l.outputs[usize::from(guard.first_output)..][..usize::from(guard.noutputs)];
    assert_eq!((rows.len(), rows[0].to, rows[0].target), (1, 3, 1));
    assert_eq!(l.machines.iter().map(|m| m.name.as_str()).collect::<Vec<_>>()[0], "story");
    // A volume of an entity carries it; scenery does not.
    let m = &sample().game.scenes[0].map;
    let of = |n: &str| m.volumes.iter().filter(|v| usize::from(v.entity) == ent(n) + 1).count();
    assert_eq!((of("test_phone"), of("test_mission_crate"), of("test_door_room")), (1, 1, 1));
    assert_eq!(m.volumes.iter().filter(|v| v.entity == 0).count(), 5);
    // What can disappear hides nothing.
    assert!(m.occluders.iter().all(|v| v.entity == 0));
}

/// The game's keys of a class of the engine follow the engine's, and have their constants.
#[test]
fn a_game_adds_keys_to_a_class_of_the_engine() {
    let c = compile_with(&assets(), &Options::of("features", &["features"])).unwrap();
    let h = emit_c::emit_data_h(&c.game).unwrap();
    for d in
        ["DATA_KEY_NPC_SPAWNER_WEAPON 6", "DATA_KEY_NPC_SPAWNER_AMMO 7", "DATA_POOL_WEAPON_COUNT 2"]
    {
        assert!(h.contains(&format!("#define {d}\n")), "{d}");
    }
    assert!(!h.contains("DATA_KEY_NPC_SPAWNER_TYPE"), "the engine's own are E_KEY_*");
    let l = &c.game.logic;
    let thug = l.ents.iter().find(|e| e.name == "features_thug").unwrap();
    assert_eq!(l.keys[usize::from(thug.first_key) + 6..][..2], [1, 90]);
}

/// What a door may cover once open is in the box of its chunk, and in the PVS targets.
#[test]
fn a_door_reaches_where_it_opens() {
    let c = compile_with(&assets(), &Options::of("features", &["features"])).unwrap();
    let map = &c.game.scenes[0].map;
    let gate = map.chunks.iter().flat_map(|ch| &ch.instances).find(|i| i.reach == 3 * 256);
    assert!(gate.is_some(), "the gate slides 3 m");
    // The leaf is 2.25 m tall on a floor of 0.25 m, and rises by 3 m.
    assert!(f64::from(map.chunks[0].bmax[1]) / 256.0 >= 5.5, "{:?}", map.chunks[0].bmax);
    let turning = map.chunks.iter().flat_map(|ch| &ch.instances).filter(|i| i.reach > 3 * 256);
    assert_eq!(turning.count(), 1, "the turning door reaches across its circle");
}

#[test]
fn wrong_entities_are_refused() {
    let scene = "scenes/test.scene.json";
    let add = |e: Value| move |s: &mut Value| s["entities"].as_array_mut().unwrap().push(e);
    let relay = |out: Value| json!({ "id": "r", "class": "logic_relay", "outputs": [out] });
    let msg = |t: &str, i: &str| json!({ "on": "OnTrigger", "target": t, "input": i });
    for (e, expected) in [
        (json!({ "id": "r", "class": "nope" }), "unknown class \"nope\""),
        (json!({ "id": "r" }), "it needs a `class`"),
        (json!({ "id": "r", "class": "player" }), "always there"),
        (json!({ "id": "r", "class": "func_button" }), "needs a `zone`"),
        (json!({ "id": "r", "class": "item_pickup", "pos": [8, 0, 8] }), "needs an `object`"),
        (
            json!({ "id": "r", "class": "item_pickup", "object": "pistol", "pos": [8, 0, 8],
                    "keys": { "weapon": "bazooka" } }),
            "not an object of the pool",
        ),
        (json!({ "id": "r", "class": "prop_dynamic" }), "needs an `object`"),
        (json!({ "id": "r", "class": "npc_spawner" }), "needs the key \"type\""),
        (
            json!({ "id": "r", "class": "npc_spawner", "keys": { "type": "dragon" } }),
            "\"dragon\" does not exist",
        ),
        (json!({ "id": "r", "class": "logic_auto", "keys": { "x": 1 } }), "no key \"x\""),
        (
            json!({ "id": "r", "object": "block_low", "name": "n", "pos": [31, 0, 31] }),
            "scenery (prop_static) has no name",
        ),
        (
            json!({ "id": "r", "object": "block_low", "class": "prop_dynamic",
                    "pos": [12, 0.25, 12] }),
            "cells without a floor",
        ),
        (relay(msg("nobody", "Trigger")), "no entity is named \"nobody\""),
        (relay(msg("phone", "Trigger")), "no input \"Trigger\""),
        (relay(msg("!player", "GiveAmmo")), ""),
        (relay(json!({ "on": "OnDeath", "target": "r", "input": "Trigger" })), "no such output"),
        (
            relay(json!({ "on": "OnTrigger", "target": "r", "input": "Kill", "param": 1 })),
            "takes no parameter",
        ),
        (
            relay(json!({ "on": "OnTrigger", "target": "r", "input": "Kill", "delay": -1 })),
            "is not in 0..=",
        ),
    ] {
        let r = sample_edited(scene, add(e.clone()));
        if expected.is_empty() {
            // The value of OnTrigger (int) goes along.
            assert!(r.is_ok(), "{e}");
        } else {
            let got = error(r);
            assert!(got.contains(expected), "{e}: {got}");
        }
    }
    // An output without a value cannot feed an input that needs one.
    let e = json!({ "id": "a", "class": "logic_auto", "outputs": [
        { "on": "OnMapSpawn", "target": "!player", "input": "GiveAmmo" } ] });
    assert!(logic_error(scene, add(e)).contains("needs a parameter"));
}

#[test]
fn wrong_gamestates_are_refused() {
    let file = "gamestates/mission_01.gamestate.json";
    for (path, v, expected) in [
        ("/start", json!("nope"), "no state \"nope\""),
        ("/states/report/on", json!([{ "output": "x", "do": [] }]), "output \"x\""),
        ("/states/report/on", json!([{ "do": [] }]), "one of `output`"),
        ("/states/report/on", json!([{ "result": "*", "do": [] }]), "a state with `run`"),
        ("/states/report/on", json!([{ "after": 0, "do": [] }]), "more than 0"),
        ("/states/report/enter", json!([{ "goto": "fight" }]), "not in `enter`"),
        ("/states/report/enter", json!([{ "add": "nope", "value": 1 }]), "not declared"),
        ("/states/report/enter", json!([{ "set_flag": "nope" }]), "not declared"),
        ("/states/report/data", json!({ "nope": 1 }), "state_data"),
        ("/states/report/loadgroups", json!(["test/mission_01"]), "already loaded"),
        ("/states/report/loadgroups", json!(["test/nope"]), "does not exist"),
        ("/states/fight/on", json!([]), "nothing goes to the state \"report\""),
        ("/states/report/run", json!("story"), "running itself"),
        ("/flags", json!(["f"]), "flags are declared by"),
        (
            "/states/report/on",
            json!([{ "after": 1, "do": [{ "goto": "fight" }, "snapshot"] }]),
            "must be the last",
        ),
        (
            "/states/report/on",
            json!([{ "after": 1, "if": [{ "once": "mission_01.x" }], "do": [] }]),
            "no result \"x\"",
        ),
        ("/states/report/on", json!([{ "after": 1, "do": [{ "finish": "x" }] }]), "no result"),
    ] {
        let got = logic_error(file, |g| {
            let (parent, key) = path.rsplit_once('/').unwrap();
            g.pointer_mut(parent).unwrap()[key] = v.clone();
        });
        assert!(got.contains(expected), "{path} = {v}: {got}");
    }
    let got = logic_error("project.json", |p| p["gamestates"] = json!(["mission_02"]));
    assert!(got.contains("run by both"), "{got}");
    let got = logic_error("project.json", |p| p["gamestates"] = json!(["story"]));
    assert!(got.contains("listed twice"), "{got}");
}

#[test]
fn a_scene_other_than_the_start_one_can_have_roads() {
    let o = Options::of("test", &["city", "test", "test_room"]);
    let c = compile_with(&assets(), &o).unwrap();
    let data = emit_c::emit_data_c(&c.game);
    assert!(
        data.contains("e_road_graph s_roads =") && data.contains("e_road_graph s_city_roads =")
    );
    assert!(data.contains(".roads=&s_city_roads"));
}

#[test]
fn a_game_can_start_anywhere() {
    let start = |s: &str| {
        let start: StartAt = s.parse().unwrap();
        assert_eq!(start.to_string().parse::<StartAt>().unwrap(), start);
        let scenes = start.scene.starts_with("test").then(|| vec!["test_room".to_string()]);
        let o = Options { start: Some(start), scenes };
        compile_with(&assets(), &o).map(|c| (c.game.start().name.clone(), c.game))
    };
    // The scene it starts in is added.
    let (name, g) = start("test:from_room").unwrap();
    assert_eq!((name.as_str(), g.scenes.len()), ("test", 2));
    let from = g.start().spawns.iter().find(|s| s.0 == "from_room").unwrap().1;
    assert_eq!((g.start().spawn.pos, g.start().spawn.yaw), (from.pos, from.yaw));
    // The ground gives the height.
    let (_, g) = start("city@131,108,90").unwrap();
    let there = g.start().spawn;
    assert_eq!([there.pos[0], there.pos[2]], [131 << 16, 108 << 16]);
    assert_eq!(there.yaw, degrees_to_angle(90.0));
    assert!(format!("{:#}", start("test:nowhere").err().unwrap()).contains("\"nowhere\""));
    assert!(format!("{:#}", start("test@9999,0,0").err().unwrap()).contains("outside"));
    for bad in ["", "a b", "test@1,2", "test@a,b,c", "test:"] {
        assert!(bad.parse::<StartAt>().is_err(), "{bad:?}");
    }
}

#[test]
fn each_scene_has_its_sun() {
    let (_d, tmp) = copy_assets();
    edit(&tmp.join("scenes/test_room.scene.json"), |s| {
        s["environment"]["sun"] = json!({ "direction": [0, -1, 0], "ambient": 0.1 });
    });
    let (a, b) = (compile_with(&tmp, &small()).unwrap().game, sample().game);
    let room = a.scenes.iter().find(|s| s.name == "test_room").unwrap();
    assert_eq!((room.sun_dir, room.ambient, room.relight), ([0, 1 << 16, 0], 26, true));
    assert!(!a.start().relight && b.scenes.iter().all(|s| !s.relight));
    assert_eq!((a.start().sun_dir, a.start().ambient), (b.start().sun_dir, b.start().ambient));
    let light = |g: &IrGame| -> Vec<u8> {
        g.meshes.iter().flat_map(|m| m.faces.iter().map(|f| f.light)).collect()
    };
    assert_eq!(light(&a), light(&b), "the faces have the light of the start scene");
    let e = error(sample_with(|s| s["environment"]["sun"]["ambient"] = json!(2)));
    assert!(e.contains("sun.ambient"), "{e}");
}

#[test]
fn the_project_gives_objects_to_the_roles() {
    let roles = |f: fn(&mut Value)| sample_edited("project.json", f);
    let h = |c: &Compiled| emit_c::emit_data_h(&c.game).unwrap();
    let c = roles(|p| {
        p["objects"] = json!({ "player": "player", "car": [
            { "object": "block_low", "profile": "sedan", "weight": 2 },
            { "object": "car", "profile": "sedan" }] });
    });
    let c = c.unwrap();
    assert!(h(&c).contains("#define DATA_OBJECT_PLAYER 11\n"));
    assert!(!h(&c).contains("DATA_OBJECT_CAR"));
    let pool =
        "#define DATA_POOL_CAR(X)  \\\n    X(BLOCK_LOW, 1, SEDAN) \\\n    X(CAR, 5, SEDAN)\n";
    assert!(h(&c).contains(pool), "{}", h(&c));
    let picks = "#define DATA_POOL_CAR_PICKS(X)  \\\n    X(0) X(0) \\\n    X(1)\n";
    assert!(h(&c).contains(picks), "{}", h(&c));
    assert!(h(&c).contains("#define DATA_POOL_CAR_COUNT 2\n"));
    assert!(h(&c).contains("#define DATA_POOL_PEDESTRIAN_COUNT 0\n"));
    assert!(h(&c).contains("#define DATA_VEHICLE_PROFILE_SEDAN_MAX_SPEED 917504\n"));
    assert!(h(&c).contains("#define DATA_ACTOR_PROFILE_WALKER_CORPSE 65535\n"));
    assert!(h(&c).contains("#define DATA_OBJECT_IMPACT 0xFFFFu\n"));
    for (bad, what) in [
        (roles(|p| p["objects"]["player"] = json!("nobody")), "not an object"),
        (roles(|p| p["objects"]["boat"] = json!("car")), "not a role"),
        (roles(|p| p["objects"] = json!({})), "\"player\" has no object"),
        (roles(|p| p["objects"]["car"] = json!("car")), "takes a list"),
        (roles(|p| p["objects"]["impact"] = json!([])), "takes one object"),
        (roles(|p| p["objects"]["car"][0]["object"] = json!("boat")), "not an object"),
        (roles(|p| p["objects"]["car"][0]["profile"] = json!("walker")), "walker.vehicle.json"),
        (roles(|p| p["objects"]["car"][0]["weight"] = json!(0)), "weight 0"),
        (roles(|p| p["texts"] = json!({ "a": "b" })), "is missing"),
    ] {
        let e = error(bad);
        assert!(e.contains(what), "{e}");
    }
    // A vehicle cannot be placed without an object.
    let (_d, tmp) = copy_assets();
    edit(&tmp.join("project.json"), |p| p["objects"] = json!({ "player": "player" }));
    edit(&tmp.join("scenes/test.scene.json"), |s| {
        s["entities"].as_array_mut().unwrap().push(json!({
            "id": "v", "class": "vehicle_spawner", "pos": [31, 0, 24], "keys": { "type": "car" } }));
    });
    let e = error(compile_with(&tmp, &small()));
    assert!(e.contains("has the role \"car\""), "{e}");
}

#[test]
fn weapons_are_a_pool_with_profiles() {
    let h = |c: &Compiled| emit_c::emit_data_h(&c.game).unwrap();
    let c = sample();
    let pool = "#define DATA_POOL_WEAPON(X)  \\\n    X(PISTOL, ";
    assert!(h(&c).contains(pool), "{}", h(&c));
    assert!(h(&c).contains("#define DATA_WEAPON_PROFILE_PISTOL_PERIOD 26\n"));
    assert!(h(&c).contains("#define DATA_WEAPON_PROFILE_RIFLE_RANGE 1703936\n"));
    assert!(h(&c).contains("#define DATA_WEAPON_PROFILE_RIFLE_IMPACT 65535\n"));
    let text = c.game.texts.iter().position(|t| t.0 == "weapon_rifle").unwrap();
    assert!(h(&c).contains(&format!("#define DATA_WEAPON_PROFILE_RIFLE_TEXT {text}\n")));
    let roles = |f: fn(&mut Value)| sample_edited("project.json", f);
    let nine = |p: &mut Value| {
        let one = json!({ "object": "pistol", "profile": "pistol" });
        let mut list = vec![one; 9];
        for (k, o) in list.iter_mut().enumerate() {
            o["object"] = json!(
                [
                    "pistol",
                    "rifle",
                    "car",
                    "player",
                    "corpse",
                    "impact",
                    "ramp",
                    "door",
                    "streetlamp"
                ][k]
            );
        }
        p["objects"]["weapon"] = json!(list);
    };
    let e = error(roles(nine));
    assert!(e.contains("more than 8 in a pool of weapons"), "{e}");
    let e = error(roles(|p| p["objects"]["weapon"][0]["profile"] = json!("sedan")));
    assert!(e.contains("sedan.weapon.json"), "{e}");
    // An item names a weapon of the pool: its number, from 1.
    let item = |weapon: &str| {
        let weapon = weapon.to_string();
        sample_edited("scenes/test.scene.json", move |s| {
            s["entities"].as_array_mut().unwrap().push(json!({
                "id": "w", "class": "item_pickup", "object": "rifle", "pos": [31, 0, 24],
                "keys": { "weapon": weapon } }));
        })
    };
    let (none, rifle) = (item("").unwrap().game.logic.keys, item("rifle").unwrap().game.logic.keys);
    let differ: Vec<_> = none.iter().zip(&rifle).filter(|k| k.0 != k.1).collect();
    assert_eq!(differ, [(&0, &2)]);
    let e = error(item("car"));
    assert!(e.contains("not an object of the pool \"weapon\""), "{e}");
}

#[test]
fn triggers_may_ask_for_a_driver() {
    let trigger = |keys: Value| {
        sample_edited("scenes/test.scene.json", move |s| {
            s["entities"].as_array_mut().unwrap().push(json!({
                "id": "t", "class": "trigger_once", "pos": [31, 0, 24], "keys": keys,
                "zone": { "base": [[-1, -1], [1, -1], [1, 1], [-1, 1]], "bottom": 0, "top": 2 } }));
        })
    };
    let keys = |c: Compiled| c.game.logic.keys;
    let (plain, driver) = (
        keys(trigger(json!({})).unwrap()),
        keys(trigger(json!({ "activator": "in_vehicle" })).unwrap()),
    );
    assert_eq!(plain.len(), driver.len());
    let differ: Vec<_> = plain.iter().zip(&driver).filter(|k| k.0 != k.1).collect();
    assert_eq!(differ, [(&0, &2)], "activator 2, vehicle -1 in both");
    assert!(plain.contains(&-1));
    let e = error(trigger(json!({ "activator": "boat" })));
    assert!(e.contains("does not exist"), "{e}");
    let e = error(trigger(json!({ "vehicle": "nobody" })));
    assert!(e.contains("no entity"), "{e}");
}

#[test]
fn a_spawner_may_choose_an_object_of_its_pool() {
    let spawner = |class: &str, ty: &str, object: &str| {
        let (class, ty, object) = (class.to_string(), ty.to_string(), object.to_string());
        sample_edited("scenes/test.scene.json", move |s| {
            s["entities"].as_array_mut().unwrap().push(json!({
                "id": "v", "class": class, "pos": [31, 0, 24],
                "keys": { "type": ty, "object": object } }));
        })
    };
    let keys = |c: Compiled| c.game.logic.keys;
    let (any, car) =
        (spawner("vehicle_spawner", "car", ""), spawner("vehicle_spawner", "car", "car"));
    let (any, car) = (keys(any.unwrap()), keys(car.unwrap()));
    let differ: Vec<_> = any.iter().zip(&car).filter(|k| k.0 != k.1).collect();
    assert_eq!(differ, [(&0, &1)]);
    let e = error(spawner("vehicle_spawner", "car", "pistol"));
    assert!(e.contains("not an object of the pool"), "{e}");
    let e = error(spawner("npc_spawner", "player", "player"));
    assert!(e.contains("is not a pool"), "{e}");
    spawner("npc_spawner", "pedestrian", "pedestrian").unwrap();
}

#[test]
fn files_may_be_in_any_folder() {
    let (_d, tmp) = copy_assets();
    let all = tmp.join("world/all");
    std::fs::create_dir_all(&all).unwrap();
    for dir in ["scenes", "objects", "cutscenes", "gamestates", "textures"] {
        for e in std::fs::read_dir(tmp.join(dir)).unwrap() {
            let p = e.unwrap().path();
            std::fs::rename(&p, all.join(p.file_name().unwrap())).unwrap();
        }
        std::fs::remove_dir(tmp.join(dir)).unwrap();
    }
    for o in [Options::default(), small(), Options::of("bends", &["bends"])] {
        let (a, b) = (compile_with(&assets(), &o).unwrap(), compile_with(&tmp, &o).unwrap());
        assert!(emit_c::emit_data_c(&a.game) == emit_c::emit_data_c(&b.game));
        assert!(emit_c::emit_data_h(&a.game).unwrap() == emit_c::emit_data_h(&b.game).unwrap());
    }
    std::fs::copy(all.join("car.object.json"), tmp.join("car.object.json")).unwrap();
    assert!(error(compile(&tmp)).contains("two files are named \"car\""));
}

#[test]
fn every_error_is_reported() {
    use tinyengine_compiler::source::errors;
    let (_d, tmp) = copy_assets();
    let all = |dir: &Path| errors::list(&compile_with(dir, &small()).err().unwrap());
    let has = |list: &[String], texts: &[&str]| {
        assert_eq!(list.len(), texts.len(), "{list:#?}");
        for t in texts {
            assert!(list.iter().any(|e| e.contains(t)), "{t}: {list:#?}");
        }
    };
    let object = |name: &str| tmp.join(format!("objects/{name}.object.json"));
    let (car, door) =
        (std::fs::read(object("car")).unwrap(), std::fs::read(object("door")).unwrap());
    // Files that cannot be read.
    std::fs::write(object("car"), "{").unwrap();
    std::fs::write(object("door"), "[]").unwrap();
    let story = tmp.join("gamestates/story.gamestate.json");
    let text = std::fs::read(&story).unwrap();
    std::fs::write(&story, "{}").unwrap();
    has(&all(&tmp), &["car.object", "door.object", "story.gamestate"]);
    std::fs::write(&story, text).unwrap();
    // Objects that cannot be compiled.
    let gone = |from: &[u8]| {
        String::from_utf8_lossy(from).replace("\"material\": \"", "\"material\": \"x")
    };
    std::fs::write(object("car"), gone(&car)).unwrap();
    std::fs::write(object("door"), gone(&door)).unwrap();
    has(&all(&tmp), &["object \"car\"", "object \"door\""]);
    std::fs::write(object("car"), &car).unwrap();
    std::fs::write(object("door"), &door).unwrap();
    // Entities, in two scenes and a cutscene.
    let bad = |v: &mut Value, n: usize| {
        for k in 0..n {
            v["entities"].as_array_mut().unwrap().push(json!({
                "id": format!("bad_{k}"), "object": "nothing", "pos": [1, 0, 1] }));
        }
    };
    edit(&tmp.join("scenes/test.scene.json"), |v| bad(v, 2));
    edit(&tmp.join("scenes/test_room.scene.json"), |v| bad(v, 1));
    let list = all(&tmp);
    has(&list, &["scene test: instance \"bad_0\"", "\"bad_1\"", "scene test_room: instance"]);
    // Messages and gamestates.
    let fix = |v: &mut Value| {
        let l = v["entities"].as_array_mut().unwrap();
        l.retain(|e| !e["id"].as_str().unwrap().starts_with("bad_"));
        for k in 0..2 {
            l.push(json!({ "id": format!("relay_{k}"), "class": "logic_relay", "pos": [1, 0, 1],
                "outputs": [{ "on": "OnTrigger", "target": "nobody", "input": "Trigger" }] }));
        }
    };
    edit(&tmp.join("scenes/test.scene.json"), fix);
    edit(&tmp.join("scenes/test_room.scene.json"), |v| {
        v["entities"].as_array_mut().unwrap().retain(|e| e["id"] != "bad_0");
    });
    edit(&tmp.join("gamestates/mission_01.gamestate.json"), |g| g["start"] = json!("nowhere"));
    has(&all(&tmp), &["scene test: entity \"relay_0\"", "\"relay_1\"", "gamestate \"mission_01\""]);
}

#[test]
fn panels_are_entities() {
    let g = compile_with(&assets(), &Options::of("title", &["title", "city"])).unwrap().game;
    let ent = |n: &str| g.logic.ents.iter().position(|e| e.name == n).unwrap();
    let (title, play) = (ent("ui_title"), ent("ui_title_play"));
    assert_eq!(play, title + 1);
    // The title, its buttons "play" and "continue", and the HUD.
    assert_eq!((g.logic.ents[title].scene, g.logic.ui_ents), (0xFF, 4));
    let panel = g.ui.panels.iter().find(|p| p.name == "title").unwrap();
    assert_eq!(usize::from(panel.ent), title);
    let button = panel.widgets.iter().find(|w| w.kind == 4).unwrap();
    assert_eq!(usize::from(button.ent), play);
    // The gamestate listens to the button.
    let l = &g.logic.ents[play];
    assert_eq!((l.noutputs, g.logic.outputs[usize::from(l.first_output)].to), (1, 3));
    let h = emit_c::emit_data_h(&g).unwrap();
    for name in ["DATA_UI_PANEL_TITLE 1", "DATA_UI_VALUE_HEALTH 0", "DATA_ENT_UI_TITLE_PLAY "] {
        assert!(h.contains(&format!("#define {name}")), "{name}");
    }
    let hud = &g.ui.panels[0];
    assert_eq!(hud.widgets[0].text.as_deref(), Some("Vie \u{1}!"));
    assert_eq!(hud.widgets[5].text.as_deref(), Some("\u{2}'"));
}

#[test]
fn panels_are_checked() {
    let err = |f: fn(&mut Value)| logic_error("ui/title.ui.json", f);
    for (e, expected) in [
        (err(|p| p["widgets"][2]["text"] = json!("{nope}")), "the value \"nope\""),
        (err(|p| p["widgets"][2]["text"] = json!("{text:nope}")), "no text \"nope\""),
        (err(|p| p["widgets"][2]["text"] = json!("\u{4e2d}")), "no glyph"),
        (
            err(|p| p["widgets"][0] = json!({"type":"image","pos":[0,0],"image":"no"})),
            "no image \"no\"",
        ),
        (
            err(|p| {
                p["outputs"] = json!([{"on":"OnPressed","target":"!self","input":"Hide"}]);
            }),
            "no such output",
        ),
        (
            err(|p| {
                p["widgets"][3]["outputs"] =
                    json!([{"on":"OnPressed","target":"ui/nope","input":"Hide"}]);
            }),
            "no entity is named \"ui/nope\"",
        ),
        (err(|p| p["widgets"][3]["id"] = json!("Play")), "not a valid name"),
        (err(|p| p["type"] = json!("overlay")), "are for menus"),
    ] {
        assert!(e.contains(expected), "{expected:?} not in {e}");
    }
    // A pattern without `ui/` never reaches a panel, and `*` stays in one level.
    let only = |t: &str| {
        let t = t.to_string();
        logic_error("ui/title.ui.json", move |p| {
            p["outputs"] = json!([{"on":"OnCancel","target":t,"input":"Press"}]);
        })
    };
    assert!(only("title").contains("no entity"));
    assert!(only("ui/*").contains("no input \"Press\""));
}
