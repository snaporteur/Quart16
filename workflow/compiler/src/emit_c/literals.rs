//! C text: literals, names, comments and arrays.

use std::fmt::Write as _;

use super::layout::{CStruct, E_VTX16};

/// An `e_vtx16` initializer.
pub(super) fn vtx(v: [i16; 3]) -> String {
    E_VTX16.init(&[("x", v[0].to_string()), ("y", v[1].to_string()), ("z", v[2].to_string())])
}

/// An `e_fx` literal with its value in metres as a comment.
pub(super) fn fx(v: i32) -> String {
    format!("{v}/*{:.4}*/", f64::from(v) / 65536.0)
}

/// A brace-enclosed list.
pub(super) fn list<T: ToString>(v: &[T]) -> String {
    let items: Vec<String> = v.iter().map(|x| x.to_string()).collect();
    format!("{{{}}}", items.join(","))
}

/// `expr` when `cond` holds, else `NULL`.
pub(super) fn ptr_or_null(cond: bool, expr: String) -> String {
    if cond { expr } else { "NULL".into() }
}

/// `s`, safe inside a C comment.
pub(super) fn comment(s: &str) -> String {
    s.replace("*/", "* /")
}

/// Upper-case C identifier fragment for a macro name.
pub(super) fn macro_name(s: &str) -> String {
    s.chars()
        .map(|c| if c.is_ascii_alphanumeric() { c.to_ascii_uppercase() } else { '_' })
        .collect()
}

/// A C string literal of the UTF-8 bytes of `s`, in plain ASCII (three-digit octal escapes,
/// which no following digit can extend; `?` escaped against trigraphs).
pub(super) fn c_string(s: &str) -> String {
    let mut o = String::from("\"");
    for b in s.bytes() {
        match b {
            b'"' | b'\\' | b'?' => {
                o.push('\\');
                o.push(char::from(b));
            }
            b'\n' => o.push_str("\\n"),
            0x20..=0x7e => o.push(char::from(b)),
            _ => {
                let _ = write!(o, "\\{b:03o}");
            }
        }
    }
    o.push('"');
    o
}

/// Writes a `static const` array of hexadecimal numbers.
pub(super) fn hex_array<T: Into<u32> + Copy>(
    o: &mut String,
    ty: &str,
    name: &str,
    v: &[T],
    digits: usize,
    per_line: usize,
) {
    let _ = writeln!(o, "static const {ty} {name}[{}] = {{", v.len());
    for line in v.chunks(per_line) {
        let items: Vec<String> =
            line.iter().map(|&x| format!("0x{:0digits$X}", x.into())).collect();
        let _ = writeln!(o, "    {},", items.join(","));
    }
    o.push_str("};\n");
}

/// Writes a `static const` array, `per_line` items on a line.
pub(super) fn rows_array(o: &mut String, ty: &str, name: &str, rows: &[String], per_line: usize) {
    let _ = writeln!(o, "static const {ty} {name}[{}] = {{", rows.len());
    for line in rows.chunks(per_line) {
        let _ = writeln!(o, "    {},", line.join(","));
    }
    o.push_str("};\n");
}

/// Writes a `static const` array of structs, one per line with its index and a label.
pub(super) fn struct_array(
    o: &mut String,
    s: &CStruct,
    name: &str,
    rows: &[String],
    label: impl Fn(usize) -> String,
) {
    let _ = writeln!(o, "static const {} {name}[{}] = {{", s.name, rows.len());
    for (i, r) in rows.iter().enumerate() {
        let _ = writeln!(o, "    {r}, /* {i}: {} */", label(i));
    }
    o.push_str("};\n");
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn c_strings_are_plain_ascii() {
        assert_eq!(c_string("a \"b\"\n?"), r#""a \"b\"\n\?""#);
        assert_eq!(c_string("é1\\"), r#""\303\2511\\""#);
    }
}
