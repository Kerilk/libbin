# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [3.0.0] - 2026-12-10

### Breaking Changes
- **Uniform keyword-argument signatures**: Standardized `.load`, `.dump`, `.convert`, `.size`, and `.shape` (and `#__load`, `#__dump`, `#__convert`, `#__size`, `#__shape`, `#__set_load_state`, `#__set_dump_state`, `#__set_convert_state`, `#__set_size_state`) across `Structure`, `Union`, `Enum`, `Bitfield`, and scalar types using `endian:` (`:little`/`:big`), `input_endian:`, `output_endian:`, `length:`, `offset:`, `limit:`, `parent:`, `index:`, `previous_offset:`, and `kind:`.
- **Normalized endianness API**: Removed boolean `LibBin.big`, `LibBin.big=`, `LibBin.default_big?`, `Structure.endian_big`, and `__input_big`/`__output_big` in favor of `LibBin.default_endian` (`:little` / `:big`), `LibBin.default_endian=`, `LibBin.with_endian(:little | :big)`, `LibBin.resolve_endian`, `Structure.endian`, and `__input_endian`/`__output_endian`.
- **Top-level `Enum` and `Bitfield` namespaces & clean DSL/setters**: Promoted `LibBin::Enum` and `LibBin::Bitfield` to top-level namespaces (removing `LibBin::Structure::Enum` and `LibBin::Structure::Bitfield`) and removed legacy setter aliases `set_type`, `set_type_size`, `set_map`, `set_bit_order`, and `set_always_align` in favor of DSL methods and setters `type`/`type=`, `map`/`map=`, `bit_order`/`bit_order=`, and `always_align`/`always_align=`.
- **Strict boolean 1-bit `Bitfield` entries**: Single-bit fields declared as `1` or `:bool` decode to `true`/`false`, default to `false` on `.new`, expose `flag?` predicates, and raise `TypeError` if assigned/dumped with non-boolean values such as integers (`[1, :uint]` / `[1, :int]` opts into numeric 1-bit fields).
- **Context-scoped transient state**: Load/dump/convert state (`__input`, `__output`, `__parent`, `__index`, `__position`, `__iterator`, etc.) now lives on the active C `libbin_ctx_t` context stack rather than being permanently allocated or retained on loaded `Structure` instances.

### Added
- Declarative inline `Structure.enum` and `Structure.bitfield` DSL helpers (`enum :kind, :uint16, { ... }`, `bitfield :flags, :uint16, { ... }`), optional-argument class DSL methods (`type`, `map`, `bit_order`, `always_align`), and symbol scalar shorthand names on `Enum.type` / `Bitfield.type` (`:uint16`, `:int32_le`, etc.).
- Generalized `offset:` and `limit:` window keywords and native binary `String` input across every `.load` entry point (`Structure`, `Union`, `Enum`, `Bitfield`, and scalars).
- `length: :eof` support on fixed-width primitives and fixed-size scalar-leaf structures.

### Performance
- Stack-allocated transient `cStructure_state`, eliminating per-instance state allocation and GC mark overhead across large object graphs.
- Expanded C bulk / `LIBBIN_ALL_SCALAR_LEAF` fast paths to cover `count: N`, `length: :eof`, `count: :eof`, `Enum`, and `Bitfield` fields, plus direct `RSTRING_PTR` reads without temporary `StringIO` allocation.

## [2.2.0] - 2026-12-06

### Added
- **Class-level endianness (`Structure.endian`)**: Declare `endian :little` / `endian :big` (or `nil` to clear) on any `Structure` subclass; inherited automatically by subclasses and inline `struct`/`union` definitions, while explicit `input_big`/`output_big` parameters and `convert` still take precedence.
- **Bounded IO windows (`byte_size:` & `Structure.load(..., offset:, limit:)`)**:
  - Added `offset:` and `limit:` keyword options to `Structure.load` so sub-structures can be parsed directly from an arbitrary byte slice of a `String`, `StringIO`, `IO::Buffer`, or `IO` without creating temporary slice/stream wrappers.
  - Added per-field `byte_size:` option enforcing a hard input window during `load`/`convert` (restoring the previous bound via `rb_ensure` and advancing past trailing bytes or raising on overflow) and zero-padding to `byte_size:` during `dump`.
- **EOF-bounded arrays & strings (`count: :eof`, `:eof` length)**:
  - Added `count: :eof` to read elements until stream or `byte_size:`/`limit:` EOF (handling trailing alignment padding on `sequence: true` fields and guarding against zero-byte infinite loops).
  - Added `:eof` length support to `Str` (`string :field, :eof`) and `ZStr` (`zstring :field, :eof`, trimming at NUL if present or reading to the window end).
- **Enum ergonomics (`Enum.decode`/`Enum.encode`, enum bitfields)**:
  - Exposed `Enum.decode` and `Enum.encode` class helpers (preserving unknown raw values).
  - Added enum-typed `Bitfield` subfields via `field: [bits, MyEnum]` or `field: { bits:, enum: MyEnum }` on both compiled fast paths and generic fallback accessors.
- **Extended floating-point scalar types (`Borland48`, `Float80`, `Float128`)**:
  - Added `Borland48`/`Borland48_LE`/`Borland48_BE` (6-byte, decoded as `Float`), `Float80`/`Float80_LE`/`Float80_BE` (10-byte, decoded as `BigDecimal`), and `Float128`/`Float128_LE`/`Float128_BE` (16-byte, decoded as `BigDecimal`), with DSL helpers (`borland48`, `float80`, `float128` + `_le`/`_be`) and `TYPE_MAP` entries.
  - Added runtime dependency on `bigdecimal` in `libbin.gemspec`.

### Fixed
- Fixed `LibBin::ValidationError` message formatting in `expect:` failures containing binary NUL bytes (previously raised `ArgumentError: string contains null byte` instead of `LibBin::ValidationError`).
- Fixed C GC root registration ordering during `define_cField` and `define_data_types` initialization (`rb_re_dot_dot` and string constants are now pinned with `rb_gc_register_mark_object` immediately upon creation).

## [2.1.0] - 2026-12-05

### Added
- **DSL & reverse-engineering ergonomics**:
  - Added `LibBin::Union` and inline `union` DSL (named and anonymous, with C11-style `struct` support).
  - Added inline `Structure.struct` and nameless `field` / `struct` / `union` embedding with promoted member accessors.
  - Added tagged dispatch via `Structure.choice` with `Symbol`/`String`/`Proc` tags, value or `===` matchers (`Range`, etc.), `default:`, and `align:`.
  - Added layout directives `skip` (with configurable `fill:` byte), `align_to` / `pad_to`, and fixed-record `stride`.
  - Added configurable `null_offset:` sentinel (default `0`, supporting `nil`/`false` or custom sentinels such as `-1`).
  - Upgraded `Bitfield` with `bit_order: :msb`, per-field `:bool` (and `?` predicates), and per-field `signed:` overrides.
  - Added `zstring`, `string(..., trim: true)`, and `UTF16` / `UTF16_LE` / `UTF16_BE` (plus `Raw` variants).
  - Added non-seekable / streaming IO support (`IO.pipe`, `Zlib::GzipReader` / `GzipWriter`, duck-typed streams).
  - Added `DataShape#leaves`, `DataShape#gaps`, `DataShape#overlaps`, and `DataShape#to_table` layout inspection helpers.
- **Performance fast paths**:
  - Direct C buffer fast paths for `String`, `StringIO`, and `IO::Buffer`, plus zero-copy direct pack/swap on large scalar vectors (`> 256` bytes).
  - Cached override bitflags and direct scalar / nested `Structure` C dispatch without per-field Ruby method calls, with hoisted scalar-leaf vector loops and output buffer pre-sizing.
  - Compiled straight-line encode/decode/initializer fast paths for `Bitfield` subclasses.
- **Structured errors & modern Ruby hygiene**:
  - Added `LibBin::Error < RuntimeError` and subclasses `LibBin::EOFError`, `LibBin::ValidationError`, and `LibBin::AlignmentError` carrying `structure`, `field`, `offset`, and `index`.
  - Added GC compaction support (`rb_gc_mark_movable` and `dcompact` on `Field` and `Structure`).
  - Switched `LibBin.big` and `LibBin.output` to Fiber-local storage and added scoped `LibBin.with_endian` / `LibBin.with_output` helpers.
  - Marked the C extension `rb_ext_ractor_safe(true)` with Ractor-shareable `Field`, `Enum`, `Bitfield`, and per-Ractor structure flag caching.
- **Packaging & CI**:
  - Added `LibBin::VERSION`, `.yardopts`, `Rakefile`, and GitHub Actions CI covering Ruby `3.1`–`4.0` across Linux, macOS, and Windows.

### Changed
- Evaluated `Field` string expressions in an isolated binding (`Struct`/`Structure` method-lookup race and local-variable shadowing elimination).
- `cField#initialize` and `Structure#__decode_seek_offset` now use fixed C arity (`11` and `4` arguments).
- Modularized `lib/libbin/data_types.rb` into focused files (`data_shape.rb`, `utf16.rb`, `enum.rb`, `bitfield.rb`, `union.rb`).
- Updated minimum supported Ruby version in `libbin.gemspec` to `>= 3.1.0`.

### Fixed
- Fixed IEEE-754 half-precision and PlatinumGames half (`pghalf`) rounding and shift undefined behavior in C conversions.
- Evaluated field `condition:` before performing `offset:` / `align:` stream seeks.
- Fixed `Structure.size` when `length` is given, `Int8`/`UInt8` range checking, `Bitfield` signed/remainder handling, `Structure.inherited` state copying, and `DataRange` shape compaction.

## [2.0.0]

- Initial Ruby 2.x/3.x release with C extension (`libbin_c`) supporting declarative binary `Structure`, `Enum`, `Bitfield`, `DataShape`, `Half`, and `PGHalf`.
