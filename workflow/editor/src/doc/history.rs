//! Undo and redo: snapshots of a document's content.

use std::sync::Arc;

use super::content::Content;

/// Most steps kept.
const MAX_STEPS: usize = 200;

pub struct History {
    pub now: Arc<Content>,
    /// The content on the disk.
    pub saved: Arc<Content>,
    undo: Vec<Arc<Content>>,
    redo: Vec<Arc<Content>>,
}

impl History {
    pub fn new(content: Content) -> Self {
        let now = Arc::new(content);
        Self { saved: now.clone(), now, undo: Vec::new(), redo: Vec::new() }
    }

    /// Changes the content: one step to undo.
    pub fn edit(&mut self, f: impl FnOnce(&mut Content)) {
        let mut content = (*self.now).clone();
        f(&mut content);
        self.undo.push(std::mem::replace(&mut self.now, Arc::new(content)));
        self.redo.clear();
        if self.undo.len() > MAX_STEPS {
            self.undo.remove(0);
        }
    }

    pub fn undo(&mut self) {
        if let Some(c) = self.undo.pop() {
            self.redo.push(std::mem::replace(&mut self.now, c));
        }
    }

    pub fn redo(&mut self) {
        if let Some(c) = self.redo.pop() {
            self.undo.push(std::mem::replace(&mut self.now, c));
        }
    }

    pub fn can_undo(&self) -> bool {
        !self.undo.is_empty()
    }

    pub fn can_redo(&self) -> bool {
        !self.redo.is_empty()
    }

    /// Something differs from the disk. Undoing back to what was saved is not a change.
    pub fn dirty(&self) -> bool {
        !Arc::ptr_eq(&self.now, &self.saved)
    }

    pub fn mark_saved(&mut self) {
        self.saved = self.now.clone();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::doc::Kind;

    #[test]
    fn steps_are_undone_redone_and_forgotten() {
        let (_t, dir) = crate::doc::tests::assets();
        let path = dir.join("gamestates/story.gamestate.json");
        let mut h = History::new(Content::load(Kind::Gamestate, &path).unwrap());
        let start = |h: &History| match &*h.now {
            Content::Gamestate(g) => g.files[0].1.start.clone(),
            _ => panic!(),
        };
        let set = |h: &mut History, s: &str| {
            h.edit(|c| match c {
                Content::Gamestate(g) => g.files[0].1.start = s.into(),
                _ => panic!(),
            });
        };
        set(&mut h, "m1");
        set(&mut h, "m2");
        h.undo();
        assert_eq!((start(&h).as_str(), h.dirty()), ("m1", true));
        h.undo();
        assert_eq!((start(&h).as_str(), h.dirty()), ("free", false));
        h.undo();
        h.redo();
        assert_eq!(start(&h), "m1");
        h.mark_saved();
        assert!(!h.dirty());
        set(&mut h, "free");
        assert!(!h.can_redo() && h.can_undo() && h.dirty());
        for _ in 0..2 * MAX_STEPS {
            set(&mut h, "m1");
        }
        assert_eq!(h.undo.len(), MAX_STEPS);
    }
}
