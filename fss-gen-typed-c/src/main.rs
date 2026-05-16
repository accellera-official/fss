//! fss-gen-typed-c — CDDL → C typed-accessor codegen.
//!
//! Reads a CDDL file containing FSS descriptor definitions, emits a
//! header (.h) declaring typed setter / getter wrappers around
//! `fss_bag_t`, and an optional implementation (.c) realising them.
//!
//! Coverage:
//!   - Top-level record types  `name = { field: type, ... }`
//!   - Top-level enum-of-strings  `name = "a" / "b" / "c"`
//!   - Top-level leaf typedefs  `name = uint .size 8`, `name = bstr`,
//!     `name = tstr`, etc.
//!   - Field types: tstr, bstr, uint, int, float64, bool
//!   - Optional fields (`? key:`)
//!   - **Cross-references**: a record field whose type is another
//!     defined type in the same package (or another) emits the
//!     correct C type and a runtime dependency.
//!
//! Out of scope (still):
//!   - Lists `[* T]`             — emit placeholder + comment
//!   - Generics
//!   - Tagged values, control operators (`.cbor`, `.regexp`, …)
//!
//! Generated code uses `encoding="raw"` (host C struct memcpy);
//! cross-process transports apply CBOR on top of the bag-level
//! serialisation.

use anyhow::{anyhow, Context, Result};
use cddl::ast::{CDDL, Group, GroupChoice, GroupEntry, Rule, Type, Type1, Type2};
use clap::Parser;
use std::collections::HashSet;
use std::fmt::Write as _;
use std::fs;
use std::path::PathBuf;

#[derive(Parser, Debug)]
#[command(name = "fss-gen-typed-c", version, about)]
struct Args {
    /// Input CDDL file.
    #[arg(short, long)]
    input: PathBuf,

    /// Output C header (.h).
    #[arg(short, long)]
    output: PathBuf,

    /// Optional output C implementation (.c).  If omitted, no .c is
    /// emitted and the user must hand-write or otherwise provide
    /// implementations for the declared accessors.
    #[arg(short = 'c', long)]
    output_impl: Option<PathBuf>,

    /// Package name as it appears in qnames (e.g. "fss-community:basics").
    #[arg(short = 'p', long)]
    package: Option<String>,

    /// C type/function prefix (e.g. "fss-community-basics" → fss_community_basics_*).
    #[arg(short = 't', long)]
    prefix: String,
}

fn main() -> Result<()> {
    let args = Args::parse();

    let cddl_src = fs::read_to_string(&args.input)
        .with_context(|| format!("reading {}", args.input.display()))?;

    let cddl = cddl::parser::cddl_from_str(&cddl_src, true)
        .map_err(|e| anyhow!("CDDL parse error: {e}"))?;

    let pkg = args.package
        .or_else(|| extract_package_from_header(&cddl_src))
        .ok_or_else(|| anyhow!("no package name; pass --package or add `; Package: ...` header"))?;

    /* First pass: collect every top-level rule name so cross-references
     * resolve correctly later. */
    let mut user_types: HashSet<String> = HashSet::new();
    for rule in &cddl.rules {
        if let Rule::Type { rule, .. } = rule {
            user_types.insert(rule.name.ident.to_string());
        }
    }

    let prefix = args.prefix.clone();
    let pkg_clone = pkg.clone();
    let user_types_ref = &user_types;
    let prefix_ref = &prefix;

    /* Second pass: emit header. */
    let mut header = String::new();
    emit_header(&mut header, &cddl, &pkg_clone, &prefix, user_types_ref)?;
    fs::write(&args.output, header)
        .with_context(|| format!("writing {}", args.output.display()))?;
    eprintln!("wrote {}", args.output.display());

    /* Optional implementation. */
    if let Some(impl_path) = args.output_impl {
        let mut impl_src = String::new();
        emit_impl(&mut impl_src, &cddl, &pkg_clone, prefix_ref, user_types_ref, &args.output)?;
        fs::write(&impl_path, impl_src)
            .with_context(|| format!("writing {}", impl_path.display()))?;
        eprintln!("wrote {}", impl_path.display());
    }
    Ok(())
}

fn extract_package_from_header(src: &str) -> Option<String> {
    for line in src.lines().take(40) {
        let l = line.trim_start_matches([';', ' ']);
        if let Some(rest) = l.strip_prefix("Package:") {
            return Some(rest.trim().to_string());
        }
    }
    None
}

/* ------------------------------------------------------------------------- */
/*  Type classification                                                      */
/* ------------------------------------------------------------------------- */

#[derive(Debug)]
enum TypeShape {
    Record(Vec<(String, FieldType, bool /*optional*/)>),
    EnumOfStrings(Vec<String>),
    LeafAlias(FieldType),
    Unsupported(String),
}

#[derive(Debug, Clone)]
enum FieldType {
    Tstr,
    Bstr,
    Uint,
    Int,
    Float64,
    Bool,
    /// Reference to another user-defined type (record / enum / leaf).
    /// Holds the original CDDL identifier; the consumer translates it
    /// to a C type as `<ident>_t` (with `-` → `_`).
    Ref(String),
    /// `[* T]` and similar — currently emit a placeholder.
    List(Box<FieldType>),
    Other(String),
}

fn classify(ty: &Type, user_types: &HashSet<String>) -> TypeShape {
    /* Enum-of-strings? */
    let strs: Vec<String> = ty.type_choices.iter()
        .filter_map(|tc| match &tc.type1.type2 {
            Type2::TextValue { value, .. } => Some(value.to_string()),
            _ => None,
        })
        .collect();
    if !strs.is_empty() && strs.len() == ty.type_choices.len() {
        return TypeShape::EnumOfStrings(strs);
    }

    if ty.type_choices.len() != 1 {
        return TypeShape::Unsupported("multi-choice non-string union".into());
    }
    let t1: &Type1 = &ty.type_choices[0].type1;

    match &t1.type2 {
        Type2::Map { group, .. } => parse_record(group, user_types),
        Type2::Typename { .. } | Type2::UintValue { .. } => {
            let ft = simple_field_type(ty, user_types);
            TypeShape::LeafAlias(ft)
        }
        Type2::Array { .. } => {
            /* Could be list-of-T at top level — emit as leaf alias to a list */
            TypeShape::LeafAlias(simple_field_type(ty, user_types))
        }
        _ => TypeShape::Unsupported("unrecognised top-level type".into()),
    }
}

fn parse_record(group: &Group, user_types: &HashSet<String>) -> TypeShape {
    if group.group_choices.len() != 1 {
        return TypeShape::Unsupported("group with alternatives".into());
    }
    let gc: &GroupChoice = &group.group_choices[0];
    let mut fields = Vec::new();
    for entry in &gc.group_entries {
        let (entry, _) = entry;
        if let GroupEntry::ValueMemberKey { ge, .. } = entry {
            let key = ge.member_key.as_ref();
            let key_name = match key {
                Some(cddl::ast::MemberKey::Bareword { ident, .. }) => {
                    ident.ident.to_string()
                }
                Some(cddl::ast::MemberKey::Value { value, .. }) => {
                    value.to_string()
                }
                _ => continue,
            };
            let optional = ge.occur.is_some();
            let ft = simple_field_type(&ge.entry_type, user_types);
            fields.push((key_name, ft, optional));
        }
    }
    TypeShape::Record(fields)
}

fn simple_field_type(ty: &Type, user_types: &HashSet<String>) -> FieldType {
    if ty.type_choices.len() != 1 {
        return FieldType::Other("union".into());
    }
    let t2 = &ty.type_choices[0].type1.type2;
    match t2 {
        Type2::Typename { ident, .. } => {
            let name = ident.ident.to_string();
            match name.as_str() {
                "tstr" | "text"     => FieldType::Tstr,
                "bstr" | "bytes"    => FieldType::Bstr,
                "uint"              => FieldType::Uint,
                "int"               => FieldType::Int,
                "float64" | "float" => FieldType::Float64,
                "bool"              => FieldType::Bool,
                _ if user_types.contains(&name) => FieldType::Ref(name),
                _                   => FieldType::Other(name),
            }
        }
        Type2::Array { group, .. } => {
            if let Some(gc) = group.group_choices.first() {
                if let Some((entry, _)) = gc.group_entries.first() {
                    if let GroupEntry::ValueMemberKey { ge, .. } = entry {
                        let inner = simple_field_type(&ge.entry_type, user_types);
                        return FieldType::List(Box::new(inner));
                    } else if let GroupEntry::TypeGroupname { ge, .. } = entry {
                        /* `[* fss-some-type]` parses as a typegroupname entry */
                        let name = ge.name.ident.to_string();
                        let inner = if user_types.contains(&name) {
                            FieldType::Ref(name)
                        } else {
                            FieldType::Other(name)
                        };
                        return FieldType::List(Box::new(inner));
                    }
                }
            }
            FieldType::Other("complex array".into())
        }
        _ => FieldType::Other("complex".into()),
    }
}

/* ------------------------------------------------------------------------- */
/*  Header emission                                                          */
/* ------------------------------------------------------------------------- */

fn c_type_name(rule_name: &str) -> String {
    rule_name.replace('-', "_")
}

fn c_field_type(ft: &FieldType) -> String {
    match ft {
        FieldType::Tstr            => "const char *".to_string(),
        FieldType::Bstr            => "const uint8_t *".to_string(),
        FieldType::Uint            => "uint64_t".to_string(),
        FieldType::Int             => "int64_t".to_string(),
        FieldType::Float64         => "double".to_string(),
        FieldType::Bool            => "bool".to_string(),
        FieldType::Ref(name)       => format!("{}_t", c_type_name(name)),
        FieldType::List(_)         => "/* list — unsupported */ void *".to_string(),
        FieldType::Other(_)        => "/* unsupported */ uintptr_t".to_string(),
    }
}

fn local_name(rule_name: &str, prefix: &str) -> String {
    let prefix_dash = prefix.replace('_', "-");
    rule_name.strip_prefix(&format!("{prefix_dash}-"))
        .unwrap_or(rule_name)
        .replace('-', "_")
}

fn qname_for(rule_name: &str, package: &str, prefix: &str) -> String {
    let local = rule_name.strip_prefix(&format!("{}-", prefix.replace('_', "-")))
        .unwrap_or(rule_name);
    format!("{package}/{local}")
}

fn emit_header(out: &mut String, cddl: &CDDL, pkg: &str,
               prefix: &str, user_types: &HashSet<String>) -> Result<()> {
    let guard = format!("{}_GENERATED_H",
        prefix.to_uppercase().replace('-', "_"));

    writeln!(out, "/* AUTO-GENERATED by fss-gen-typed-c — DO NOT EDIT.")?;
    writeln!(out, " * Source CDDL package: {pkg}")?;
    writeln!(out, " */")?;
    writeln!(out)?;
    writeln!(out, "#ifndef {guard}")?;
    writeln!(out, "#define {guard}")?;
    writeln!(out, "#include \"fss/bag.h\"")?;
    writeln!(out, "#include <stdbool.h>")?;
    writeln!(out, "#include <stddef.h>")?;
    writeln!(out, "#include <stdint.h>")?;
    writeln!(out)?;
    writeln!(out, "#ifdef __cplusplus\nextern \"C\" {{\n#endif")?;

    for rule in &cddl.rules {
        if let Rule::Type { rule, .. } = rule {
            let name = rule.name.ident.to_string();
            let qname = qname_for(&name, pkg, prefix);
            match classify(&rule.value, user_types) {
                TypeShape::Record(fields) =>
                    emit_record_decl(out, &name, &qname, &fields, prefix)?,
                TypeShape::EnumOfStrings(variants) =>
                    emit_enum_decl(out, &name, &qname, &variants, prefix)?,
                TypeShape::LeafAlias(ft) =>
                    emit_leaf_decl(out, &name, &qname, &ft, prefix)?,
                TypeShape::Unsupported(why) => {
                    writeln!(out, "/* {name}: unsupported by codegen ({why}) */")?;
                }
            }
        }
    }

    writeln!(out, "\n#ifdef __cplusplus\n}}\n#endif\n#endif")?;
    Ok(())
}

fn emit_record_decl(out: &mut String, name: &str, qname: &str,
                    fields: &[(String, FieldType, bool)], prefix: &str) -> Result<()> {
    let c_struct = c_type_name(name);
    let local = local_name(name, prefix);

    writeln!(out, "\n/* qname: \"{qname}\" */")?;
    writeln!(out, "typedef struct {c_struct} {{")?;
    for (k, t, opt) in fields {
        let mark = if *opt { "   /* optional */" } else { "" };
        let ck = k.replace('-', "_");
        writeln!(out, "    {} {ck};{mark}", c_field_type(t))?;
        if matches!(t, FieldType::Bstr) {
            writeln!(out, "    size_t {ck}_len;")?;
        }
        if matches!(t, FieldType::List(_)) {
            writeln!(out, "    size_t {ck}_len;")?;
        }
    }
    writeln!(out, "}} {c_struct}_t;")?;
    writeln!(out, "int  fss_bag_set_{local}(fss_bag_t *b, const {c_struct}_t *v);")?;
    writeln!(out, "bool fss_bag_get_{local}(const fss_bag_t *b, {c_struct}_t *out);")?;
    Ok(())
}

fn emit_enum_decl(out: &mut String, name: &str, qname: &str,
                  variants: &[String], prefix: &str) -> Result<()> {
    let c_enum = c_type_name(name);
    let local = local_name(name, prefix);
    let upper = c_enum.to_uppercase();

    writeln!(out, "\n/* qname: \"{qname}\" */")?;
    writeln!(out, "typedef enum {c_enum} {{")?;
    for (i, v) in variants.iter().enumerate() {
        let v_up = v.to_uppercase().replace('-', "_");
        writeln!(out, "    {upper}_{v_up} = {i},")?;
    }
    writeln!(out, "}} {c_enum}_t;")?;
    writeln!(out, "int  fss_bag_set_{local}(fss_bag_t *b, {c_enum}_t v);")?;
    writeln!(out, "bool fss_bag_get_{local}(const fss_bag_t *b, {c_enum}_t *out);")?;
    Ok(())
}

fn emit_leaf_decl(out: &mut String, name: &str, qname: &str,
                  ft: &FieldType, prefix: &str) -> Result<()> {
    let c_alias = c_type_name(name);
    let local = local_name(name, prefix);

    writeln!(out, "\n/* qname: \"{qname}\" */")?;
    match ft {
        FieldType::Bstr => {
            writeln!(out, "/* leaf bstr */")?;
            writeln!(out, "int  fss_bag_set_{local}(fss_bag_t *b, const uint8_t *data, size_t len);")?;
            writeln!(out, "bool fss_bag_get_{local}(const fss_bag_t *b, const uint8_t **out_data, size_t *out_len);")?;
        }
        _ => {
            let ct = c_field_type(ft);
            /* Strip leading "const " for the typedef target — typedef
             * to a const-qualified pointer is fine, but a typedef to
             * `const uint64_t` is harmless and slightly odd; keep as-is. */
            writeln!(out, "typedef {ct} {c_alias}_t;")?;
            writeln!(out, "int  fss_bag_set_{local}(fss_bag_t *b, {c_alias}_t v);")?;
            writeln!(out, "bool fss_bag_get_{local}(const fss_bag_t *b, {c_alias}_t *out);")?;
        }
    }
    Ok(())
}

/* ------------------------------------------------------------------------- */
/*  Implementation emission                                                  */
/* ------------------------------------------------------------------------- */

fn emit_impl(out: &mut String, cddl: &CDDL, pkg: &str,
             prefix: &str, user_types: &HashSet<String>,
             header_path: &PathBuf) -> Result<()> {
    let header_filename = header_path.file_name()
        .map(|s| s.to_string_lossy().to_string())
        .unwrap_or_else(|| "generated.h".to_string());

    writeln!(out, "/* AUTO-GENERATED by fss-gen-typed-c — DO NOT EDIT.")?;
    writeln!(out, " * Implementation for {pkg}")?;
    writeln!(out, " */")?;
    writeln!(out)?;
    writeln!(out, "#include \"{header_filename}\"")?;
    writeln!(out, "#include <string.h>")?;
    writeln!(out)?;

    /* Everyone uses encoding="raw" and version "0.1.0" by default. */
    let version_default = "0.1.0";

    for rule in &cddl.rules {
        if let Rule::Type { rule, .. } = rule {
            let name = rule.name.ident.to_string();
            let qname = qname_for(&name, pkg, prefix);
            match classify(&rule.value, user_types) {
                TypeShape::Record(_) =>
                    emit_record_impl(out, &name, &qname, version_default, prefix)?,
                TypeShape::EnumOfStrings(_) =>
                    emit_enum_impl(out, &name, &qname, version_default, prefix)?,
                TypeShape::LeafAlias(ft) =>
                    emit_leaf_impl(out, &name, &qname, &ft, version_default, prefix)?,
                TypeShape::Unsupported(_) => {}
            }
        }
    }
    Ok(())
}

fn emit_record_impl(out: &mut String, name: &str, qname: &str,
                    version: &str, prefix: &str) -> Result<()> {
    let c_struct = c_type_name(name);
    let local = local_name(name, prefix);

    writeln!(out, "\n/* {qname} */")?;
    writeln!(out, "int")?;
    writeln!(out, "fss_bag_set_{local}(fss_bag_t *b, const {c_struct}_t *v)")?;
    writeln!(out, "{{")?;
    writeln!(out, "    return fss_bag_add(b, \"{qname}\", \"{version}\", \"raw\",")?;
    writeln!(out, "                       v, sizeof *v);")?;
    writeln!(out, "}}")?;
    writeln!(out, "bool")?;
    writeln!(out, "fss_bag_get_{local}(const fss_bag_t *b, {c_struct}_t *out)")?;
    writeln!(out, "{{")?;
    writeln!(out, "    const fss_bag_field_t *f = fss_bag_lookup(b, \"{qname}\");")?;
    writeln!(out, "    if (!f || f->bytes_len != sizeof *out) return false;")?;
    writeln!(out, "    memcpy(out, f->bytes, sizeof *out);")?;
    writeln!(out, "    return true;")?;
    writeln!(out, "}}")?;
    Ok(())
}

fn emit_enum_impl(out: &mut String, name: &str, qname: &str,
                  version: &str, prefix: &str) -> Result<()> {
    let c_enum = c_type_name(name);
    let local = local_name(name, prefix);

    writeln!(out, "\n/* {qname} */")?;
    writeln!(out, "int")?;
    writeln!(out, "fss_bag_set_{local}(fss_bag_t *b, {c_enum}_t v)")?;
    writeln!(out, "{{")?;
    writeln!(out, "    uint32_t buf = (uint32_t)v;")?;
    writeln!(out, "    return fss_bag_add(b, \"{qname}\", \"{version}\", \"raw\",")?;
    writeln!(out, "                       &buf, sizeof buf);")?;
    writeln!(out, "}}")?;
    writeln!(out, "bool")?;
    writeln!(out, "fss_bag_get_{local}(const fss_bag_t *b, {c_enum}_t *out)")?;
    writeln!(out, "{{")?;
    writeln!(out, "    const fss_bag_field_t *f = fss_bag_lookup(b, \"{qname}\");")?;
    writeln!(out, "    if (!f || f->bytes_len != sizeof(uint32_t)) return false;")?;
    writeln!(out, "    uint32_t v;")?;
    writeln!(out, "    memcpy(&v, f->bytes, sizeof v);")?;
    writeln!(out, "    *out = ({c_enum}_t)v;")?;
    writeln!(out, "    return true;")?;
    writeln!(out, "}}")?;
    Ok(())
}

fn emit_leaf_impl(out: &mut String, name: &str, qname: &str,
                  ft: &FieldType, version: &str, prefix: &str) -> Result<()> {
    let c_alias = c_type_name(name);
    let local = local_name(name, prefix);

    writeln!(out, "\n/* {qname} */")?;
    match ft {
        FieldType::Bstr => {
            writeln!(out, "int")?;
            writeln!(out, "fss_bag_set_{local}(fss_bag_t *b, const uint8_t *data, size_t len)")?;
            writeln!(out, "{{")?;
            writeln!(out, "    return fss_bag_add(b, \"{qname}\", \"{version}\", \"raw\",")?;
            writeln!(out, "                       data, len);")?;
            writeln!(out, "}}")?;
            writeln!(out, "bool")?;
            writeln!(out, "fss_bag_get_{local}(const fss_bag_t *b, const uint8_t **out_data, size_t *out_len)")?;
            writeln!(out, "{{")?;
            writeln!(out, "    const fss_bag_field_t *f = fss_bag_lookup(b, \"{qname}\");")?;
            writeln!(out, "    if (!f) return false;")?;
            writeln!(out, "    *out_data = f->bytes;")?;
            writeln!(out, "    *out_len  = f->bytes_len;")?;
            writeln!(out, "    return true;")?;
            writeln!(out, "}}")?;
        }
        _ => {
            writeln!(out, "int")?;
            writeln!(out, "fss_bag_set_{local}(fss_bag_t *b, {c_alias}_t v)")?;
            writeln!(out, "{{")?;
            writeln!(out, "    return fss_bag_add(b, \"{qname}\", \"{version}\", \"raw\",")?;
            writeln!(out, "                       &v, sizeof v);")?;
            writeln!(out, "}}")?;
            writeln!(out, "bool")?;
            writeln!(out, "fss_bag_get_{local}(const fss_bag_t *b, {c_alias}_t *out)")?;
            writeln!(out, "{{")?;
            writeln!(out, "    const fss_bag_field_t *f = fss_bag_lookup(b, \"{qname}\");")?;
            writeln!(out, "    if (!f || f->bytes_len != sizeof *out) return false;")?;
            writeln!(out, "    memcpy(out, f->bytes, sizeof *out);")?;
            writeln!(out, "    return true;")?;
            writeln!(out, "}}")?;
        }
    }
    Ok(())
}
