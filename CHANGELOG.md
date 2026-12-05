# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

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
