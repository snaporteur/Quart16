//! The size model of the generated data, for the budget report.

use super::layout::{
    E_ANIMATION, E_CELL, E_CHARACTER, E_CHUNK, E_CUT_ACTOR, E_CUT_CAMERA, E_CUT_EVENT, E_CUT_POSE,
    E_CUT_SUBTITLE, E_CUTSCENE, E_FACE, E_FONT, E_GAME_DATA, E_IMPOSTOR, E_IMPOSTOR_FRAME,
    E_INSTANCE, E_MATERIAL, E_MESH, E_PALETTE, E_PART, E_PREFAB, E_PROP, E_ROAD_GRAPH, E_ROAD_LANE,
    E_ROAD_NODE, E_SLOPE, E_SPAWN, E_TEXTURE, E_UV, E_VOLREF, E_VOLUME, E_VTX16, E_VXZ,
    TARGET_PTR_SIZE,
};
use crate::ir::{CHUNK_CELLS, IrGame, IrMesh, IrRoads};

/// Flash bytes of the generated data on the device targets, by section.
#[derive(Debug, Clone, Copy, Default)]
pub struct Sizes {
    /// Vertices, faces, UVs and `e_mesh` headers.
    pub meshes: usize,
    /// Texels and `e_texture` headers.
    pub textures: usize,
    /// `e_palette` (base colours) and the shade LUT.
    pub palettes: usize,
    /// Cells, instances and `e_chunk` headers.
    pub chunks: usize,
    /// PVS masks.
    pub pvs: usize,
    /// Materials, prefabs and `e_game_data`.
    pub tables: usize,
    /// Road graph: nodes, lanes, exits, routes and chunk lists.
    pub roads: usize,
    /// Volumes, their points, the chunks' volume lists and the props.
    pub volumes: usize,
    /// The font, its glyphs, and the texts with their table.
    pub text: usize,
    /// The cutscenes' tracks and subtitles.
    pub cutscenes: usize,
    /// The entities and the gamestates.
    pub logic: usize,
    /// The panels and their images.
    pub ui: usize,
}

impl Sizes {
    pub fn total(&self) -> usize {
        self.meshes
            + self.textures
            + self.palettes
            + self.chunks
            + self.pvs
            + self.tables
            + self.roads
            + self.volumes
            + self.text
            + self.cutscenes
            + self.logic
            + self.ui
    }
}

/// Flash bytes of the road graph on the device targets (0 when it is empty).
pub fn roads_bytes(r: &IrRoads) -> usize {
    if r.nodes.is_empty() {
        0
    } else {
        r.nodes.len() * E_ROAD_NODE.size()
            + r.lanes.len() * E_ROAD_LANE.size()
            + 2 * (r.exits.len() + r.chunk_first.len() + r.chunk_lanes.len())
            + r.routes.len()
            + E_ROAD_GRAPH.size()
    }
}

/// Flash bytes of one mesh (vertices, faces, UVs and its header) on the device targets.
pub fn mesh_bytes(m: &IrMesh) -> usize {
    m.verts.len() * E_VTX16.size()
        + m.faces.len() * E_FACE.size()
        + if m.has_uvs { 3 * m.faces.len() * E_UV.size() } else { 0 }
        + E_MESH.size()
}

/// The flash bytes of `g`.
pub fn sizes(g: &IrGame) -> Sizes {
    let mut z = Sizes {
        meshes: g.meshes.iter().map(mesh_bytes).sum(),
        textures: g.textures.iter().map(|t| t.texels.len() + E_TEXTURE.size()).sum(),
        palettes: g
            .luts
            .iter()
            .map(|l| E_PALETTE.size() + (l.lut.shade.len() + l.lut.rows.len()) * 2)
            .sum(),
        tables: g.materials.len() * E_MATERIAL.size()
            + g.prefabs.len() * E_PREFAB.size()
            + g.scenes.len() * TARGET_PTR_SIZE
            + g.prefabs
                .iter()
                .filter_map(|p| p.impostor.as_ref())
                .map(|im| E_IMPOSTOR.size() + im.frames.len() * E_IMPOSTOR_FRAME.size())
                .sum::<usize>()
            + g.prefabs
                .iter()
                .filter_map(|p| p.character.as_ref())
                .map(|c| {
                    E_CHARACTER.size()
                        + c.parts.len() * E_PART.size()
                        + c.anims
                            .iter()
                            .map(|a| {
                                E_ANIMATION.size()
                                    + (a.times.len() + a.angles.len()) * 2
                                    + a.name.len()
                                    + 1
                            })
                            .sum::<usize>()
                })
                .sum::<usize>(),
        ..Default::default()
    };
    z.text = g.font.as_ref().map_or(0, |f| E_FONT.size() + f.codes.len() * 2 + f.rows.len())
        + g.texts.iter().map(|(_, t)| TARGET_PTR_SIZE + t.len() + 1).sum::<usize>();
    z.cutscenes = g
        .cutscenes
        .iter()
        .map(|c| {
            E_CUTSCENE.size()
                + c.camera.len() * E_CUT_CAMERA.size()
                + c.actors
                    .iter()
                    .map(|a| E_CUT_ACTOR.size() + a.keys.len() * E_CUT_POSE.size())
                    .sum::<usize>()
                + c.events.len() * E_CUT_EVENT.size()
                + c.subtitles
                    .iter()
                    .map(|s| {
                        E_CUT_SUBTITLE.size()
                            + s.text.len()
                            + 1
                            + s.speaker.as_ref().map_or(0, |sp| sp.len() + 1)
                    })
                    .sum::<usize>()
        })
        .sum();
    z.logic = super::logic::size(&g.logic);
    z.ui = super::ui::size(&g.ui);
    for sc in &g.scenes {
        let m = &sc.map;
        let ninst: usize = m.chunks.iter().map(|c| c.instances.len()).sum();
        z.chunks += m.chunks.len() * (CHUNK_CELLS * CHUNK_CELLS * E_CELL.size() + E_CHUNK.size())
            + ninst * E_INSTANCE.size()
            + m.chunks.iter().map(|c| c.slopes.len()).sum::<usize>() * E_SLOPE.size();
        z.pvs += m.chunks.iter().map(|c| c.pvs.len() * 2 + c.pvs_far.len() * 4).sum::<usize>();
        z.tables += E_GAME_DATA.size() + sc.spawns.len() * E_SPAWN.size();
        z.roads += roads_bytes(&sc.roads);
        z.volumes +=
            m.volumes.iter().map(|v| E_VOLUME.size() + v.pts.len() * E_VXZ.size()).sum::<usize>()
                + m.chunks.iter().map(|c| c.vols.len()).sum::<usize>() * E_VOLREF.size()
                + m.props.len() * E_PROP.size();
    }
    z
}
