//! Byte-level edits of OptiScaler.ini. The file uses CRLF; only the changed value (or one added line) differs.
use crate::error::{Error, Result};

fn bad(msg: &str) -> Error {
    Error::Plan(format!("ini edit: {}", msg))
}

struct Line {
    start: usize,
    content_end: usize, // before the line ending
    end: usize,         // after the line ending
}

fn lines(b: &[u8]) -> Vec<Line> {
    let mut v = Vec::new();
    let mut start = 0;
    while start < b.len() {
        let nl = b[start..].iter().position(|&c| c == b'\n').map(|p| start + p);
        let end = nl.map(|p| p + 1).unwrap_or(b.len());
        let mut ce = nl.unwrap_or(b.len());
        if nl.is_some() && ce > start && b[ce - 1] == b'\r' {
            ce -= 1;
        }
        v.push(Line { start, content_end: ce, end });
        start = end;
    }
    v
}

/// `[ Name ]`; anything after the bracket is ignored, as in the parser OptiScaler uses (SimpleIni).
fn header_name(t: &[u8]) -> Option<&[u8]> {
    if !t.starts_with(b"[") {
        return None;
    }
    let close = t.iter().position(|&c| c == b']')?;
    Some(trim(&t[1..close]))
}

fn trim(s: &[u8]) -> &[u8] {
    let a = s.iter().position(|c| !c.is_ascii_whitespace()).unwrap_or(s.len());
    let z = s.iter().rposition(|c| !c.is_ascii_whitespace()).map(|p| p + 1).unwrap_or(a);
    &s[a..z]
}

/// Set `key=value` in `[section]`. Replaces only the text after `=` on the existing line (the last one if the key is
/// repeated: that is the one OptiScaler uses); if the key is
/// missing it adds one line at the end of the section (or a new section at the end of the file).
/// Line endings follow the file (CRLF if it has any CRLF).
pub fn set_value(data: &[u8], section: &str, key: &str, value: &str) -> Result<Vec<u8>> {
    for s in [section, key, value] {
        if s.contains('\r') || s.contains('\n') {
            return Err(bad("line breaks are not allowed"));
        }
    }
    if section.is_empty() || key.is_empty() || key.contains('=') || section.contains(']') || key.starts_with(';') {
        return Err(bad("empty or invalid section / key"));
    }
    let eol: &[u8] = if data.windows(2).any(|w| w == b"\r\n") { b"\r\n" } else { b"\n" };
    let ls = lines(data);
    let mut in_section = false;
    let mut sec_last_content: Option<usize> = None; // index of last non-blank line in the target section
    let mut sec_found = false;
    let mut hit: Option<(usize, usize)> = None; // the value's bytes on the line that counts
    for (i, l) in ls.iter().enumerate() {
        // A UTF-8 byte order mark in front of the first line does not count as part of it.
        let ls_start = if i == 0 && data.starts_with(b"\xEF\xBB\xBF") { l.start + 3 } else { l.start };
        let t = trim(&data[ls_start..l.content_end]);
        if let Some(name) = header_name(t) {
            in_section = name.eq_ignore_ascii_case(section.as_bytes());
            if in_section {
                sec_found = true;
                sec_last_content = Some(i);
            }
            continue;
        }
        if !in_section {
            continue;
        }
        if !t.is_empty() {
            sec_last_content = Some(i);
        }
        if t.starts_with(b";") || t.starts_with(b"#") {
            continue;
        }
        if let Some(eq) = data[l.start..l.content_end].iter().position(|&c| c == b'=') {
            let k = trim(&data[l.start..l.start + eq]);
            if k.eq_ignore_ascii_case(key.as_bytes()) {
                // Keep the spacing after '=' ("Key = old" becomes "Key = new").
                let mut vs = l.start + eq + 1;
                while vs < l.content_end && (data[vs] == b' ' || data[vs] == b'\t') {
                    vs += 1;
                }
                hit = Some((vs, l.content_end));
            }
        }
    }
    if let Some((from, to)) = hit {
        let mut out = Vec::with_capacity(data.len() + value.len());
        out.extend_from_slice(&data[..from]);
        out.extend_from_slice(value.as_bytes());
        out.extend_from_slice(&data[to..]);
        return Ok(out);
    }
    let new_line = |out: &mut Vec<u8>| {
        out.extend_from_slice(key.as_bytes());
        out.push(b'=');
        out.extend_from_slice(value.as_bytes());
        out.extend_from_slice(eol);
    };
    let mut out = Vec::with_capacity(data.len() + 64);
    if sec_found {
        let at = ls[sec_last_content.unwrap()].end;
        out.extend_from_slice(&data[..at]);
        if !data[..at].ends_with(b"\n") {
            out.extend_from_slice(eol);
        }
        new_line(&mut out);
        out.extend_from_slice(&data[at..]);
    } else {
        out.extend_from_slice(data);
        if !data.is_empty() && !data.ends_with(b"\n") {
            out.extend_from_slice(eol);
        }
        out.push(b'[');
        out.extend_from_slice(section.as_bytes());
        out.push(b']');
        out.extend_from_slice(eol);
        new_line(&mut out);
    }
    Ok(out)
}

/// Every `key=value` line as (section, key, value), in file order; the last one counts for a repeated key (the one
/// OptiScaler uses and `set_value` edits).
pub fn entries(data: &[u8]) -> Vec<(String, String, String)> {
    let text = |b: &[u8]| String::from_utf8_lossy(b).into_owned();
    let mut out: Vec<(String, String, String)> = Vec::new();
    let mut section: Option<String> = None;
    for (i, l) in lines(data).iter().enumerate() {
        let start = if i == 0 && data.starts_with(b"\xEF\xBB\xBF") { l.start + 3 } else { l.start };
        let t = trim(&data[start..l.content_end]);
        if let Some(n) = header_name(t) {
            section = Some(text(n));
            continue;
        }
        let Some(sec) = &section else { continue };
        if t.starts_with(b";") || t.starts_with(b"#") {
            continue;
        }
        let Some(eq) = t.iter().position(|&c| c == b'=') else { continue };
        let (k, v) = (text(trim(&t[..eq])), text(trim(&t[eq + 1..])));
        match out.iter_mut().find(|e| e.0.eq_ignore_ascii_case(sec) && e.1.eq_ignore_ascii_case(&k)) {
            Some(e) => e.2 = v,
            None if !k.is_empty() => out.push((sec.clone(), k, v)),
            None => {}
        }
    }
    out
}

pub fn get_value(data: &[u8], section: &str, key: &str) -> Option<String> {
    entries(data).into_iter().find(|e| e.0.eq_ignore_ascii_case(section) && e.1.eq_ignore_ascii_case(key)).map(|e| e.2)
}

#[cfg(test)]
mod tests {
    use super::*;

    const SRC: &[u8] = b"; comment\r\n[Upscalers]\r\nDx12Upscaler=auto\r\nDx11Upscaler = fsr22\r\n\r\n[Menu]\r\nShortcutKey=0x2D\r\n";

    #[test]
    fn replaces_value_only() {
        let o = set_value(SRC, "Upscalers", "Dx12Upscaler", "xess").unwrap();
        assert_eq!(&o[..], &b"; comment\r\n[Upscalers]\r\nDx12Upscaler=xess\r\nDx11Upscaler = fsr22\r\n\r\n[Menu]\r\nShortcutKey=0x2D\r\n"[..]);
        let cr = o.iter().filter(|&&c| c == b'\r').count();
        let lf = o.iter().filter(|&&c| c == b'\n').count();
        assert_eq!(cr, lf);
    }

    #[test]
    fn keeps_spacing_around_equals_and_case() {
        let o = set_value(SRC, "upscalers", "dx11upscaler", "xess").unwrap();
        assert!(String::from_utf8_lossy(&o).contains("Dx11Upscaler = xess\r\n"));
    }

    #[test]
    fn header_with_comment_and_bom_is_recognised() {
        let src = b"\xEF\xBB\xBF[A]\r\nK=1\r\n[B] ; note\r\nK=2\r\n";
        let o = set_value(src, "A", "K", "9").unwrap();
        assert_eq!(&o[..], &b"\xEF\xBB\xBF[A]\r\nK=9\r\n[B] ; note\r\nK=2\r\n"[..]);
        let o = set_value(src, "B", "K", "9").unwrap();
        assert_eq!(&o[..], &b"\xEF\xBB\xBF[A]\r\nK=1\r\n[B] ; note\r\nK=9\r\n"[..], "must not add a second [B]");
    }

    #[test]
    fn adds_missing_key_and_section_with_crlf() {
        let o = set_value(SRC, "Menu", "Scale", "1.5").unwrap();
        assert!(String::from_utf8_lossy(&o).ends_with("ShortcutKey=0x2D\r\nScale=1.5\r\n"));
        let o = set_value(SRC, "New", "A", "b").unwrap();
        assert!(String::from_utf8_lossy(&o).ends_with("[New]\r\nA=b\r\n"));
        let cr = o.iter().filter(|&&c| c == b'\r').count();
        let lf = o.iter().filter(|&&c| c == b'\n').count();
        assert_eq!(cr, lf);
        let o = set_value(SRC, "Upscalers", "Extra", "1").unwrap();
        assert!(String::from_utf8_lossy(&o).contains("Dx11Upscaler = fsr22\r\nExtra=1\r\n\r\n[Menu]"));
    }

    #[test]
    fn a_repeated_key_or_section_counts_by_its_last_line() {
        let src = b"[A]\r\nK=1\r\n[ B ] text\r\nK=5\r\n[a]\r\nK=2\r\n";
        assert_eq!(get_value(src, "A", "K").as_deref(), Some("2"));
        assert_eq!(get_value(src, "B", "K").as_deref(), Some("5"));
        let o = set_value(src, "A", "K", "9").unwrap();
        assert_eq!(&o[..], &b"[A]\r\nK=1\r\n[ B ] text\r\nK=5\r\n[a]\r\nK=9\r\n"[..]);
    }

    #[test]
    fn ignores_commented_keys_and_rejects_line_breaks() {
        let src = b"[A]\r\n;K=1\r\nK=2\r\n";
        let o = set_value(src, "A", "K", "9").unwrap();
        assert_eq!(&o[..], &b"[A]\r\n;K=1\r\nK=9\r\n"[..]);
        assert!(set_value(src, "A", "K", "1\r\n[B]").is_err());
    }
}
