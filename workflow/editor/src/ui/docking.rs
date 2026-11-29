//! Windows that float or dock: the space they dock in, and where they are at first. ImGui keeps
//! the layout, which [`crate::settings`] saves.

use std::ffi::CString;

use imgui::{Ui, sys};

/// The windows around the documents: their title, and the identity after `###`.
pub const CONTENT: &str = "Content###content";
pub const PROBLEMS: &str = "###problems";
pub const CONSOLE: &str = "Console###console";
pub const PLACE: &str = "Class to place###place";
pub const GROUPS: &str = "LoadGroups###groups";
pub const TOOL: &str = "Tool###tool";
pub const CINEMATIC: &str = "Cinematic###cinematic";
pub const ANIMATION: &str = "Animation###animation";
pub const INSPECTOR: &str = "Properties###inspector";

/// Share of the window the columns take at first.
const RIGHT: f32 = 0.18;
const BOTTOM: f32 = 0.25;

/// The dock space, over the whole content of the current window. Returns the node the documents
/// go to. With `reset`, or without a saved layout, the windows go back to their first places.
pub fn space(ui: &Ui, size: [f32; 2], reset: bool) -> u32 {
    let name = CString::new("dockspace").unwrap_or_default();
    let _ = ui;
    // SAFETY: plain calls into ImGui inside a frame and a window; the nodes are read at once and
    // not kept; the strings live until the end of the call.
    unsafe {
        let id = sys::igGetID_Str(name.as_ptr());
        let size = sys::ImVec2::new(size[0].max(1.0), size[1].max(1.0));
        if reset || sys::igDockBuilderGetNode(id).is_null() {
            default_layout(id, size);
        }
        sys::igDockSpace(id, size, 0, std::ptr::null());
        let center = sys::igDockBuilderGetCentralNode(id);
        if center.is_null() { id } else { (*center).ID }
    }
}

unsafe fn default_layout(id: u32, size: sys::ImVec2) {
    // SAFETY: see `space`.
    unsafe {
        sys::igDockBuilderRemoveNode(id);
        sys::igDockBuilderAddNode(id, sys::ImGuiDockNodeFlags_DockSpace);
        sys::igDockBuilderSetNodeSize(id, size);
        let split = |node: u32, dir: sys::ImGuiDir, share: f32| {
            let (mut a, mut b) = (0, 0);
            sys::igDockBuilderSplitNode(node, dir, share, &mut a, &mut b);
            (a, b)
        };
        let (right, rest) = split(id, sys::ImGuiDir_Right, RIGHT);
        let (bottom, _) = split(rest, sys::ImGuiDir_Down, BOTTOM);
        let (low, high) = split(right, sys::ImGuiDir_Down, 0.35);
        let (tool, high) = split(high, sys::ImGuiDir_Down, 0.65);
        // The last one docked in a node is not the one in front: the first is.
        for (w, node) in [
            (PLACE, high),
            (TOOL, tool),
            (GROUPS, low),
            (INSPECTOR, low),
            (CONTENT, bottom),
            (PROBLEMS, bottom),
            (CONSOLE, bottom),
            (CINEMATIC, bottom),
            (ANIMATION, bottom),
        ] {
            if let Ok(w) = CString::new(w) {
                sys::igDockBuilderDockWindow(w.as_ptr(), node);
            }
        }
        sys::igDockBuilderFinish(id);
    }
}

/// The node the current window is docked in, 0 for none.
pub fn node() -> u32 {
    // SAFETY: a plain call into ImGui, in a window.
    unsafe { sys::igGetWindowDockID() }
}

/// The next window goes to a node, unless it has a place already or `always` is set.
pub fn first_place(node: u32, always: bool) {
    let cond = if always { sys::ImGuiCond_Always } else { sys::ImGuiCond_FirstUseEver };
    // SAFETY: a plain call into ImGui, in a frame.
    unsafe { sys::igSetNextWindowDockID(node, cond as i32) };
}
