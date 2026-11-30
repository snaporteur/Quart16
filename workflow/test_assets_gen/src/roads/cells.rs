//! The road cells of a map, their classes and the rectangles they form.

use anyhow::{Result, bail};

/// Widest road, in cells: a run across a road longer than this is a junction.
pub(super) const MAX_ROAD_WIDTH_CELLS: usize = 8;

/// What a cell is to the road graph (see the module documentation).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) enum Class {
    None,
    Junction,
    Horizontal,
    Vertical,
}

/// Inclusive cell rectangle.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) struct Rect {
    pub x0: usize,
    pub z0: usize,
    pub x1: usize,
    pub z1: usize,
}

impl Rect {
    fn cells(&self) -> impl Iterator<Item = (usize, usize)> + '_ {
        (self.z0..=self.z1).flat_map(move |z| (self.x0..=self.x1).map(move |x| (x, z)))
    }
}

/// The classified cells of a `w` x `h` map.
pub(super) struct Cells {
    pub w: usize,
    pub h: usize,
    is_road: Vec<bool>,
    /// The component of every cell (`usize::MAX` outside the roads).
    comp: Vec<usize>,
    /// Class and bounding rectangle of each component.
    pub rects: Vec<(Class, Rect)>,
}

impl Cells {
    /// Classifies the road cells and gathers them into components, which must be rectangles.
    pub fn new(w: usize, h: usize, is_road: Vec<bool>) -> Result<Self> {
        let class = classify(w, h, &is_road);
        let (comp, rects) = components(&class, w, h)?;
        Ok(Self { w, h, is_road, comp, rects })
    }

    pub fn is_road(&self, x: usize, z: usize) -> bool {
        self.is_road[z * self.w + x]
    }

    /// Index in `rects` of the component of a road cell.
    pub fn component(&self, x: usize, z: usize) -> usize {
        self.comp[z * self.w + x]
    }
}

/// The class of every cell, from the lengths of the road runs through it along X and Z.
fn classify(w: usize, h: usize, is_road: &[bool]) -> Vec<Class> {
    // The length of the run of road cells of each cell of a line of `n` cells, written at
    // `index(k)`.
    let runs = |n: usize, index: &dyn Fn(usize) -> usize, run: &mut [usize]| {
        let mut k = 0;
        while k < n {
            if !is_road[index(k)] {
                k += 1;
                continue;
            }
            let s = k;
            while k < n && is_road[index(k)] {
                k += 1;
            }
            for i in s..k {
                run[index(i)] = k - s;
            }
        }
    };
    let mut hrun = vec![0usize; w * h];
    let mut vrun = vec![0usize; w * h];
    for z in 0..h {
        runs(w, &|x| z * w + x, &mut hrun);
    }
    for x in 0..w {
        runs(h, &|z| z * w + x, &mut vrun);
    }
    (0..w * h)
        .map(|i| {
            let (hr, vr) = (hrun[i], vrun[i]);
            if !is_road[i] {
                Class::None
            } else if hr > MAX_ROAD_WIDTH_CELLS && vr > MAX_ROAD_WIDTH_CELLS {
                Class::Junction
            } else if vr <= MAX_ROAD_WIDTH_CELLS && hr > vr {
                Class::Horizontal
            } else if hr <= MAX_ROAD_WIDTH_CELLS && vr > hr {
                Class::Vertical
            } else {
                Class::Junction
            }
        })
        .collect()
}

/// 4-connected components of the cells of each class except `None`. Returns the component of
/// every cell (`usize::MAX` for `None`) and, per component, its class and bounding rectangle.
/// Fails when a component does not fill its rectangle.
#[allow(clippy::type_complexity)]
fn components(class: &[Class], w: usize, h: usize) -> Result<(Vec<usize>, Vec<(Class, Rect)>)> {
    let mut comp = vec![usize::MAX; w * h];
    let mut rects = Vec::new();
    for start in 0..w * h {
        if class[start] == Class::None || comp[start] != usize::MAX {
            continue;
        }
        let id = rects.len();
        let cls = class[start];
        let mut r = Rect { x0: start % w, z0: start / w, x1: start % w, z1: start / w };
        let mut count = 0usize;
        let mut stack = vec![start];
        comp[start] = id;
        while let Some(i) = stack.pop() {
            count += 1;
            let (x, z) = (i % w, i / w);
            r.x0 = r.x0.min(x);
            r.x1 = r.x1.max(x);
            r.z0 = r.z0.min(z);
            r.z1 = r.z1.max(z);
            let mut push = |j: usize| {
                if class[j] == cls && comp[j] == usize::MAX {
                    comp[j] = id;
                    stack.push(j);
                }
            };
            if x > 0 {
                push(i - 1);
            }
            if x + 1 < w {
                push(i + 1);
            }
            if z > 0 {
                push(i - w);
            }
            if z + 1 < h {
                push(i + w);
            }
        }
        if count != (r.x1 - r.x0 + 1) * (r.z1 - r.z0 + 1) {
            let what = match cls {
                Class::Junction => "junction",
                _ => "road segment",
            };
            let hole = r.cells().find(|&(x, z)| comp[z * w + x] != id).unwrap();
            bail!(
                "roads: the {what} at cells ({}, {})-({}, {}) is not a rectangle (cell ({}, {}) \
                 is not part of it): roads must be straight strips of constant width meeting in \
                 rectangular junctions; fix the map",
                r.x0,
                r.z0,
                r.x1,
                r.z1,
                hole.0,
                hole.1
            );
        }
        rects.push((cls, r));
    }
    Ok((comp, rects))
}
