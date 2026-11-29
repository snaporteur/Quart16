//! Instance `props` → integers (`e_prop`): numbers, and references to texts, scenes and
//! spawns by name.

use anyhow::{Context, Result, bail};

use super::MapContext;
use crate::ir::IrProp;
use crate::source::scene::{PropValue, Scene};

/// The props of every instance, sorted by instance then key. `index` is the global index of
/// each instance of `scene`.
pub(super) fn build(scene: &Scene, index: &[u16], ctx: &MapContext) -> Result<Vec<IrProp>> {
    let mut props = Vec::new();
    for (inst, &g) in scene.instances.iter().zip(index) {
        for (k, v) in &inst.props {
            let key =
                ctx.prop_keys.binary_search(k).ok().with_context(|| format!("prop key {k:?}"))?
                    as u8;
            let value = prop_value(v, &inst.props, ctx)
                .with_context(|| format!("instance {:?}: prop {k:?}", inst.id))?;
            props.push(IrProp { instance: g, key, value });
        }
    }
    props.sort();
    Ok(props)
}

/// A prop value: an integer, or a text, scene or spawn reference turned into its index. A
/// spawn is looked up in the scene named by the instance's `"scene:"` prop, else in the
/// instance's scene.
fn prop_value(
    v: &serde_json::Value,
    props: &serde_json::Map<String, serde_json::Value>,
    ctx: &MapContext,
) -> Result<i32> {
    let scene_of = |name: &str| {
        ctx.scene_names.iter().position(|s| s == name).with_context(|| {
            format!("scene {name:?} is not compiled (scenes: {})", ctx.scene_names.join(", "))
        })
    };
    let value = PropValue::parse(v).with_context(|| format!("{v} is not a 32-bit integer"))?;
    Ok(match value {
        PropValue::Int(n) => n,
        PropValue::Text(name) => ctx
            .text_names
            .iter()
            .position(|t| t == name)
            .with_context(|| format!("text {name:?} is not in the project's `texts`"))?
            as i32,
        PropValue::Scene(name) => scene_of(name)? as i32,
        PropValue::Spawn(name) => {
            let refs: Vec<&str> = props
                .values()
                .filter_map(|p| match PropValue::parse(p) {
                    Some(PropValue::Scene(s)) => Some(s),
                    _ => None,
                })
                .collect();
            let scene = match refs.as_slice() {
                [] => ctx.scene_index,
                [one] => scene_of(one)?,
                _ => bail!(
                    "\"spawn:{name}\": the instance names several scenes, so the spawn's scene \
                     is unclear"
                ),
            };
            let spawns = &ctx.spawn_names[scene];
            spawns.iter().position(|s| s == name).with_context(|| {
                format!("spawn {name:?} is not in scene {:?}", ctx.scene_names[scene])
            })? as i32
        }
    })
}
