//! Writing the source files, in one canonical layout: the keys in the order of the types,
//! defaults left out, and every value on one line when it fits in [`WIDTH`] columns. A file
//! written by hand changes layout the first time it is written, never after.

use std::ffi::OsString;
use std::fs;
use std::io::Write as _;
use std::path::Path;

use anyhow::{Context, Result};
use serde::Serialize;

/// Columns of a line, unless a single value is longer.
const WIDTH: usize = 100;

/// The text of a source file.
pub fn to_text<T: Serialize>(file: &T) -> Result<String> {
    let json = serde_json::to_string(file)?;
    let mut rest = json.as_str();
    let mut out = String::new();
    layout(&parse(&mut rest), 0, 0, &mut out);
    out.push('\n');
    Ok(out)
}

/// Writes a source file.
pub fn save<T: Serialize>(path: &Path, file: &T) -> Result<()> {
    let text = to_text(file).with_context(|| format!("cannot write {}", path.display()))?;
    save_bytes(path, text.as_bytes())
}

/// Writes a file in one step: a crash leaves either the old one or the new one.
pub fn save_bytes(path: &Path, bytes: &[u8]) -> Result<()> {
    let mut name = OsString::from(".");
    name.push(path.file_name().unwrap_or_default());
    name.push(".tmp");
    let tmp = path.with_file_name(name);
    let write = || -> std::io::Result<()> {
        let mut f = fs::File::create(&tmp)?;
        f.write_all(bytes)?;
        f.sync_all()?;
        drop(f);
        fs::rename(&tmp, path)
    };
    write()
        .inspect_err(|_| drop(fs::remove_file(&tmp)))
        .with_context(|| format!("cannot write {}", path.display()))
}

/// A JSON value with its scalars as text: unlike `serde_json::Value`, it keeps the keys' order.
enum Node {
    Scalar(String),
    Array(Vec<Node>),
    Object(Vec<(String, Node)>),
}

/// Parses the compact JSON `serde_json` writes, which is valid and has no spaces.
fn parse(s: &mut &str) -> Node {
    match s.as_bytes()[0] {
        b'[' => Node::Array(list(s, b']', parse)),
        b'{' => Node::Object(list(s, b'}', |s| {
            let key = string(s);
            *s = &s[1..]; // the colon
            (key, parse(s))
        })),
        b'"' => Node::Scalar(string(s)),
        _ => {
            let end = s.find([',', ']', '}']).unwrap_or(s.len());
            let (t, rest) = s.split_at(end);
            *s = rest;
            Node::Scalar(t.strip_suffix(".0").unwrap_or(t).to_string())
        }
    }
}

/// The items between brackets.
fn list<T>(s: &mut &str, close: u8, item: impl Fn(&mut &str) -> T) -> Vec<T> {
    let mut items = Vec::new();
    *s = &s[1..];
    while s.as_bytes()[0] != close {
        items.push(item(s));
        if s.as_bytes()[0] == b',' {
            *s = &s[1..];
        }
    }
    *s = &s[1..];
    items
}

/// A string, with its quotes and escapes.
fn string(s: &mut &str) -> String {
    let b = s.as_bytes();
    let mut end = 1;
    while b[end] != b'"' {
        end += if b[end] == b'\\' { 2 } else { 1 };
    }
    let (t, rest) = s.split_at(end + 1);
    *s = rest;
    t.to_string()
}

/// The value on one line.
fn inline(n: &Node) -> String {
    match n {
        Node::Scalar(t) => t.clone(),
        Node::Array(a) => format!("[{}]", a.iter().map(inline).collect::<Vec<_>>().join(", ")),
        Node::Object(o) if o.is_empty() => "{}".into(),
        Node::Object(o) => {
            let items: Vec<_> = o.iter().map(|(k, v)| format!("{k}: {}", inline(v))).collect();
            format!("{{ {} }}", items.join(", "))
        }
    }
}

/// Appends a value that starts at column `col` of a line indented by `indent` levels. The file
/// itself and lists of objects or of lists always take one line per item.
fn layout(n: &Node, indent: usize, col: usize, out: &mut String) {
    let rows = match n {
        Node::Array(a) => a.len() > 1 && a.iter().any(|x| !matches!(x, Node::Scalar(_))),
        Node::Object(_) => indent == 0,
        Node::Scalar(_) => false,
    };
    let line = inline(n);
    // One column is kept for the comma that may follow.
    if matches!(n, Node::Scalar(_)) || (!rows && col + line.chars().count() < WIDTH) {
        out.push_str(&line);
        return;
    }
    let pad = "  ".repeat(indent + 1);
    let (open, close, count) = match n {
        Node::Object(o) => ('{', '}', o.len()),
        Node::Array(a) => ('[', ']', a.len()),
        Node::Scalar(_) => unreachable!(),
    };
    out.push(open);
    for i in 0..count {
        out.push('\n');
        out.push_str(&pad);
        let (key, value) = match n {
            Node::Object(o) => (format!("{}: ", o[i].0), &o[i].1),
            Node::Array(a) => (String::new(), &a[i]),
            Node::Scalar(_) => unreachable!(),
        };
        out.push_str(&key);
        layout(value, indent + 1, pad.len() + key.chars().count(), out);
        if i + 1 < count {
            out.push(',');
        }
    }
    out.push('\n');
    out.push_str(&"  ".repeat(indent));
    out.push(close);
}

#[cfg(test)]
mod tests {
    use serde_json::{Value, json};

    use super::*;
    use crate::file::Ordered;

    #[test]
    fn values_stay_on_one_line_when_they_fit() {
        let v = json!({ "a": [1.0, -2.5, 3], "b": { "c": null, "d": true }, "e": [], "f": {} });
        let text = "{\n  \"a\": [1, -2.5, 3],\n  \"b\": { \"c\": null, \"d\": true },\n  \"e\": [],\n  \"f\": {}\n}\n";
        assert_eq!(to_text(&v).unwrap(), text);
        let v = json!({ "a": [[0, 1], [2, 3]] });
        assert_eq!(to_text(&v).unwrap(), "{\n  \"a\": [\n    [0, 1],\n    [2, 3]\n  ]\n}\n");
    }

    #[test]
    fn long_values_are_split_and_lines_stay_short() {
        let v = json!({ "words": vec!["something"; 30], "o": { "x": vec![12345; 30] } });
        let text = to_text(&v).unwrap();
        assert!(text.lines().all(|l| l.len() <= WIDTH), "{text}");
        assert_eq!(serde_json::from_str::<Value>(&text).unwrap(), v);
    }

    #[test]
    fn strings_numbers_and_the_order_of_the_keys_are_kept() {
        let s = "quote \" back \\ comma, } ] é \u{a0}\n1.0";
        let o = Ordered(vec![("z".to_string(), json!(s)), ("a".to_string(), json!(0.1 + 0.2))]);
        let text = to_text(&o).unwrap();
        let back: Ordered<Value> = serde_json::from_str(&text).unwrap();
        assert_eq!(back.0, o.0);
    }

    #[test]
    fn saving_replaces_the_file_and_leaves_nothing_else() {
        let dir = tempfile::tempdir().unwrap();
        let path = dir.path().join("a.json");
        save(&path, &json!({ "v": 1 })).unwrap();
        save(&path, &json!({ "v": 2 })).unwrap();
        assert_eq!(fs::read_to_string(&path).unwrap(), "{\n  \"v\": 2\n}\n");
        assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 1);
        assert!(save(&dir.path().join("none/a.json"), &json!({})).is_err());
    }
}
