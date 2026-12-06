//! `<name>.scene.traffic.bin`: where the cars of a scene drive (`docs/formats.md` §4.3). Nodes
//! placed anywhere, joined by links, which are roads. A binary file, little-endian:
//!
//! ```text
//! "TETR", u16 version, u16 nodes, u16 links, u16 0
//! node: u16 id, u16 flags, u16 x, u16 y, u16 z, u16 radius     (12 bytes)
//! link: u16 a, u16 b, u8 ab, u8 ba, u8 width, u8 speed         (8 bytes)
//! ```

use std::collections::HashSet;
use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};

use super::terrain::CELL_M;
use super::write;

const MAGIC: &[u8; 4] = b"TETR";
pub const TRAFFIC_VERSION: u16 = 1;
/// Units of the positions and sizes in a metre (`E_ROAD_POS_ONE`).
pub const UNITS: f64 = 16.0;
/// Most nodes of a scene. The routes take a byte per lane and node: the compiler also bounds
/// that table (`MAX_ROUTE_BYTES` of the compiler's `roads.rs`).
pub const MAX_NODES: usize = 1024;
/// Most links of a scene (at most 4 lanes each, so the lane indices fit in 16 bits).
pub const MAX_LINKS: usize = 2048;
/// Most lanes of a link in one direction.
pub const MAX_LANES: u8 = 2;
/// Lane widths, units (1 m to 8 m), and the one of a new link (4 m).
pub const LANE_WIDTHS: std::ops::RangeInclusive<u8> = 16..=128;
pub const LANE_WIDTH: u8 = 64;
/// Highest speed limit, m/s.
pub const MAX_SPEED: u8 = 40;

/// Node flag: the drivers do not take turns to cross it.
pub const NODE_NO_TURNS: u16 = 1;

/// A point where roads start, end or meet. Positions are in units of 1/16 m.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Node {
    /// Unique in the scene and stable.
    pub id: u16,
    /// `NODE_*` bits.
    pub flags: u16,
    pub x: u16,
    pub y: u16,
    pub z: u16,
    /// Distance from the node at which the lanes stop and start; 0: computed from the links.
    pub radius: u16,
}

/// A straight road between two nodes. It keeps to the right.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Link {
    /// Identifiers of the nodes.
    pub a: u16,
    pub b: u16,
    /// Lanes from a to b and from b to a, not both 0.
    pub ab: u8,
    pub ba: u8,
    /// Width of a lane, units.
    pub width: u8,
    /// Speed limit, m/s; 0: none.
    pub speed: u8,
}

/// The traffic of a scene.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Traffic {
    pub nodes: Vec<Node>,
    pub links: Vec<Link>,
}

/// Metres as a file value, inside the range of the format.
pub fn units(m: f64) -> u16 {
    (m * UNITS).round().clamp(0.0, f64::from(u16::MAX)) as u16
}

impl Node {
    /// `[x, y, z]`, metres.
    pub fn pos(&self) -> [f64; 3] {
        [self.x, self.y, self.z].map(|v| f64::from(v) / UNITS)
    }
}

impl Traffic {
    /// The file of a scene; `prefix` ends with `<name>.scene`.
    pub fn path(prefix: &Path) -> PathBuf {
        let mut name = prefix.file_name().unwrap_or_default().to_os_string();
        name.push(".traffic.bin");
        prefix.with_file_name(name)
    }

    pub fn node(&self, id: u16) -> Option<&Node> {
        self.nodes.iter().find(|n| n.id == id)
    }

    /// The links of a node.
    pub fn links_of(&self, id: u16) -> impl Iterator<Item = &Link> {
        self.links.iter().filter(move |l| l.a == id || l.b == id)
    }

    /// The lowest identifier no node has.
    pub fn new_id(&self) -> u16 {
        (1..=u16::MAX).find(|i| self.node(*i).is_none()).unwrap_or(0)
    }

    /// Reads the traffic of a scene; a scene without the file has none.
    pub fn load(prefix: &Path) -> Result<Self> {
        let path = Self::path(prefix);
        if !path.exists() {
            return Ok(Self::default());
        }
        let data =
            std::fs::read(&path).with_context(|| format!("cannot read {}", path.display()))?;
        Self::parse(&data).with_context(|| format!("invalid traffic {}", path.display()))
    }

    /// Writes it. The file is left out when it is empty, unless there is one already.
    pub fn save(&self, prefix: &Path) -> Result<()> {
        let path = Self::path(prefix);
        if !path.exists() && self.nodes.is_empty() {
            return Ok(());
        }
        write::save_bytes(&path, &self.to_bytes())
    }

    pub fn parse(data: &[u8]) -> Result<Self> {
        let u16_at = |i: usize| u16::from_le_bytes([data[i], data[i + 1]]);
        if data.len() < 12 || &data[..4] != MAGIC {
            bail!("not a traffic file (it must start with \"TETR\")");
        }
        let (version, nn, nl) = (u16_at(4), usize::from(u16_at(6)), usize::from(u16_at(8)));
        if version != TRAFFIC_VERSION {
            bail!("version {version}: this tool reads version {TRAFFIC_VERSION}");
        }
        let want = 12 + 12 * nn + 8 * nl;
        if data.len() != want {
            bail!("{} bytes, expected {want} for {nn} nodes and {nl} links", data.len());
        }
        let nodes = (0..nn).map(|k| {
            let f = |i: usize| u16_at(12 + 12 * k + 2 * i);
            Node { id: f(0), flags: f(1), x: f(2), y: f(3), z: f(4), radius: f(5) }
        });
        let links = (0..nl).map(|k| {
            let o = 12 + 12 * nn + 8 * k;
            let [ab, ba, width, speed] = [4, 5, 6, 7].map(|i| data[o + i]);
            Link { a: u16_at(o), b: u16_at(o + 2), ab, ba, width, speed }
        });
        Ok(Self { nodes: nodes.collect(), links: links.collect() })
    }

    pub fn to_bytes(&self) -> Vec<u8> {
        let mut out = MAGIC.to_vec();
        let mut put = |v: u16| out.extend_from_slice(&v.to_le_bytes());
        let _ =
            [TRAFFIC_VERSION, self.nodes.len() as u16, self.links.len() as u16, 0].map(&mut put);
        for n in &self.nodes {
            let _ = [n.id, n.flags, n.x, n.y, n.z, n.radius].map(&mut put);
        }
        for l in &self.links {
            out.extend_from_slice(&l.a.to_le_bytes());
            out.extend_from_slice(&l.b.to_le_bytes());
            out.extend_from_slice(&[l.ab, l.ba, l.width, l.speed]);
        }
        out
    }

    /// What can be checked without the geometry of the roads, for a scene of `w` x `h` cells.
    pub fn check(&self, [w, h]: [usize; 2]) -> Result<()> {
        if self.nodes.len() > MAX_NODES || self.links.len() > MAX_LINKS {
            bail!(
                "{} nodes and {} links, at most {MAX_NODES} and {MAX_LINKS}",
                self.nodes.len(),
                self.links.len()
            );
        }
        let mut ids = HashSet::new();
        for n in &self.nodes {
            let [x, _, z] = n.pos();
            if n.id == 0 || !ids.insert(n.id) {
                bail!("two nodes have the identifier {}, or it is 0", n.id);
            }
            if n.flags & !NODE_NO_TURNS != 0 {
                bail!("node {}: unknown flags {:#x}", n.id, n.flags);
            }
            if x >= w as f64 * CELL_M || z >= h as f64 * CELL_M {
                bail!("node {} at ({x}, {z}) m is outside the map", n.id);
            }
        }
        let mut pairs = HashSet::new();
        for l in &self.links {
            let name = format!("the road between nodes {} and {}", l.a, l.b);
            if !ids.contains(&l.a) || !ids.contains(&l.b) || l.a == l.b {
                bail!("{name}: it must join two nodes of the scene");
            }
            if !pairs.insert((l.a.min(l.b), l.a.max(l.b))) {
                bail!("{name}: there is already one");
            }
            if l.ab > MAX_LANES || l.ba > MAX_LANES || l.ab + l.ba == 0 {
                bail!("{name}: {} + {} lanes, at most {MAX_LANES} each way", l.ab, l.ba);
            }
            if !LANE_WIDTHS.contains(&l.width) {
                bail!("{name}: lanes of {} m, from 1 to 8", f64::from(l.width) / UNITS);
            }
            if l.speed > MAX_SPEED {
                bail!("{name}: {} m/s, at most {MAX_SPEED}", l.speed);
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sample() -> Traffic {
        let node = |id, x, z| Node { id, flags: 0, x, y: 4, z, radius: 0 };
        let link = |a, b| Link { a, b, ab: 1, ba: 1, width: LANE_WIDTH, speed: 8 };
        Traffic {
            nodes: vec![node(1, 16, 32), node(7, 300, 32), node(9, 300, 500)],
            links: vec![link(1, 7), link(7, 9)],
        }
    }

    #[test]
    fn the_file_round_trips() {
        let t = sample();
        assert_eq!(t.to_bytes().len(), 12 + 3 * 12 + 2 * 8);
        assert_eq!(Traffic::parse(&t.to_bytes()).unwrap(), t);
        let dir = tempfile::tempdir().unwrap();
        let prefix = dir.path().join("a.scene");
        assert_eq!(Traffic::load(&prefix).unwrap(), Traffic::default());
        Traffic::default().save(&prefix).unwrap();
        assert!(!Traffic::path(&prefix).exists(), "nothing to write");
        t.save(&prefix).unwrap();
        assert_eq!(Traffic::load(&prefix).unwrap(), t);
        assert!(dir.path().join("a.scene.traffic.bin").exists());
    }

    #[test]
    fn broken_files_are_refused() {
        let e = |d: &[u8]| format!("{:#}", Traffic::parse(d).unwrap_err());
        let good = sample().to_bytes();
        assert!(e(b"").contains("TETR"));
        assert!(e(&good[..good.len() - 1]).contains("expected"));
        let mut v = good.clone();
        v[4] = 9;
        assert!(e(&v).contains("version 9"));
    }

    #[test]
    fn the_checks_name_the_culprit() {
        let e = |f: &dyn Fn(&mut Traffic)| {
            let mut t = sample();
            f(&mut t);
            t.check([32, 32]).map_or_else(|e| format!("{e:#}"), |()| "accepted".into())
        };
        assert_eq!(e(&|_| ()), "accepted");
        assert!(e(&|t| t.nodes[1].id = 1).contains("identifier 1"));
        assert!(e(&|t| t.nodes[1].x = 64 * 16).contains("outside"));
        assert!(e(&|t| t.nodes[0].flags = 2).contains("flags"));
        assert!(e(&|t| t.links[0].b = 8).contains("must join"));
        assert!(e(&|t| t.links[1] = t.links[0]).contains("already"));
        assert!(e(&|t| (t.links[0].ab, t.links[0].ba) = (0, 0)).contains("lanes"));
        assert!(e(&|t| t.links[0].ba = 3).contains("lanes"));
        assert!(e(&|t| t.links[0].width = 8).contains("from 1 to 8"));
        assert!(e(&|t| t.links[0].speed = 41).contains("m/s"));
    }
}
