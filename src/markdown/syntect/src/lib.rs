use std::{ffi::c_void, panic::catch_unwind, slice, str, sync::OnceLock};
use two_face::re_exports::syntect::parsing::{ParseState, Scope, ScopeStack, SyntaxSet};

fn syntaxes() -> &'static SyntaxSet {
    static SET: OnceLock<SyntaxSet> = OnceLock::new();
    SET.get_or_init(two_face::syntax::extra_newlines)
}

fn kind(stack: &ScopeStack) -> u32 {
    static RULES: OnceLock<Vec<(Scope, u32)>> = OnceLock::new();
    let rules = RULES.get_or_init(|| {
        [
            ("comment", 3),
            ("string", 2),
            ("constant.numeric", 4),
            ("constant.language", 1),
            ("keyword", 1),
            ("storage", 1),
            ("entity.name", 5),
            ("entity.other.attribute-name", 5),
            ("support", 5),
            ("markup.heading", 1),
            ("markup.raw", 2),
        ]
        .into_iter()
        .map(|(s, k)| (Scope::new(s).unwrap(), k))
        .collect()
    });
    for scope in stack.as_slice().iter().rev() {
        for (prefix, kind) in rules {
            if prefix.is_prefix_of(*scope) {
                return *kind;
            }
        }
    }
    0
}

fn highlight(source: &str, language: &str) -> Result<Vec<(usize, usize, u32)>, ()> {
    let set = syntaxes();
    let language = language.trim().to_ascii_lowercase();
    let token = match language.as_str() {
        "cpp" | "cxx" | "cc" | "hpp" => "C++",
        "py" | "python3" | "pyi" => "Python",
        "js" => "JavaScript",
        "javascriptreact" => "jsx",
        "ts" => "TypeScript",
        "typescriptreact" => "tsx",
        "rs" => "Rust",
        "sh" | "shell" | "shellscript" => "Bash",
        "yml" => "YAML",
        "csharp" | "cs" => "C#",
        other => other,
    };
    let Some(syntax) = set.find_syntax_by_token(token) else {
        return Ok(Vec::new());
    };
    let mut parser = ParseState::new(syntax);
    let mut stack = ScopeStack::new();
    let mut spans: Vec<(usize, usize, u32)> = Vec::new();
    let mut offset = 0;
    for line in source.split_inclusive('\n') {
        // Avoid pathological minified lines; reset state after a skipped line.
        if line.len() > 16384 {
            parser = ParseState::new(syntax);
            stack = ScopeStack::new();
            offset += line.len();
            continue;
        }
        let operations = parser.parse_line(line, set).map_err(|_| ())?;
        let mut start = 0;
        for (end, operation) in operations {
            push_span(&mut spans, offset + start, offset + end, kind(&stack));
            stack.apply(&operation).map_err(|_| ())?;
            start = end;
        }
        push_span(
            &mut spans,
            offset + start,
            offset + line.len(),
            kind(&stack),
        );
        offset += line.len();
    }
    Ok(spans)
}

fn push_span(spans: &mut Vec<(usize, usize, u32)>, begin: usize, end: usize, kind: u32) {
    if kind == 0 || begin == end {
        return;
    }
    if let Some(last) = spans.last_mut() {
        if last.1 == begin && last.2 == kind {
            last.1 = end;
            return;
        }
    }
    spans.push((begin, end, kind));
}

// Borrowed buffers and a synchronous callback keep allocation ownership on each
// side of the ABI. Never unwind through C++; invalid input leaves text uncoloured.
#[no_mangle]
pub unsafe extern "C" fn notaker_highlight(
    source: *const u8,
    source_len: usize,
    language: *const u8,
    language_len: usize,
    context: *mut c_void,
    emit: extern "C" fn(*mut c_void, usize, usize, u32),
) -> bool {
    if source.is_null() || language.is_null() {
        return false;
    }
    let result = catch_unwind(|| {
        let source = str::from_utf8(slice::from_raw_parts(source, source_len)).map_err(|_| ())?;
        let language =
            str::from_utf8(slice::from_raw_parts(language, language_len)).map_err(|_| ())?;
        highlight(source, language)
    });
    match result {
        Ok(Ok(spans)) => {
            for (begin, end, kind) in spans {
                emit(context, begin, end, kind);
            }
            true
        }
        _ => false,
    }
}
