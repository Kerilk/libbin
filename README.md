# libbin
Read, write and convert Binary data in Ruby.

Detailed documentation can be found here:
https://kerilk.github.io/libbin/

## Guiding Principles

The goal of libbin is to provide a declarative way to describe binary files
formats. But, as this declarative approach is not always feasible or efficient,
it also provides more procedural approaches through a series of hooks that can
be used to override the behavior of the library.

## Example

In order to showcase usages of the library, a real life example is taken. This
examples reads motion files from recent PlatinumGames games (Nier Automata,
Bayonnetta2, ...). The format description can be found here:
https://github.com/Kerilk/bayonetta_tools/wiki/Motion-Formats-(mot-files)#nier-automata-and-transformers-devastation

```ruby
require 'libbin'

# The file is seen as big structure. Sub structures will be declared inside.
# contrary to what is done in the real implementation, the order of the
# declarations will be shown in the order they are the most interesting.
class MOT2File < LibBin::Structure

  # The file header.
  class Header < LibBin::Structure
    # First field if a 4 character identifier string that is expected to be "mot\x00"
    string :id, 4, expect: "mot\x00".b
    uint32 :version
    uint16 :flags
    uint16 :frame_count
    uint32 :offset_records
    uint32 :num_records
    int8 :u_a, length: 4
    string :name, 16
  end

  # Register the header into our file structure
  field :header, Header

  # The animation records corresponding to the different animation tracks affected by
  # the animation
  class Record < LibBin::Structure
    int16 :bone_index
    int8 :animation_track
    int8 :format
    int16 :num_keys
    # field is aligned on its size byte boundary
    uint32 :offset, align: true
    
    # Custom Ruby accessors can reinterpret a field (or declare an overlaid `union`):
    def value
      [offset].pack("L").unpack("F").first
    end
    
    def value=(v)
      self.offset = [v].pack("F").unpack("L").first
      v
    end
    
    # the size of this structure is known (Some structure's size can only be known
    # at runtime.
    def self.size(*args, **kwargs)
      12
    end
  end
  
  # Register the records field.
  # The required count and offset are contained in the header.
  # Here we showcase two different ways to express those constraints,
  # using a string representing the path, or a proc accessing the
  # class instance members. Accessing and setting members is done
  # through accessors with the same name as the field.
  # There is an additional dummy record at he end of the list.
  field :records, Record, count: 'header\num_records + 1', offset: proc { header.offset_records }
  
  # The format defines many way to encode the animations tracks, with
  # incresing levels of compression, and many use interpolation with
  # cubic Hermit splines. Unless the animation track is constant
  # (format 0 (or -1 for dummy) in the record)
  
  # Format 1: 1 float value per key
  # value[frame] = keys[frame]
  class Format1 < LibBin::Structure
    # The number of keys is defined in the corresponding record.
    # Our rank in the repetition gives the index in the record vector.
    float :keys, count: proc { __parent.records[__index].num_keys }
  end
  
  # Format 2: quantized values using a 16 bit integer mutiplier
  # value[frame] = p + key[frame] * dp
  class Format2 < LibBin::Structure
    float :p
    float :dp
    uint16 :keys, count: '..\records[__index]\num_keys'
  end
  
  # Format 3: quantized values using sepecial half floats.
  # value[frame] = p + key[frame] * dp
  class Format3 < LibBin::Structure
    pghalf :p
    pghalf :dp
    uint16 :keys, count: '..\records[__index]\num_keys'
  end
  
  # Format 4: Cubic hermit splines.
  class Format4 < LibBin::Structure
    class Key < LibBin::Structure
      uint16 :index
      uint16 :padding #Could use align on the next field as well
      float :p
      float :m0
      float :m1
    end
    field :keys, Key, count: '..\records[__index]\num_keys'
  end
  
  # Format 5: Cubic hermit splines with quantization
  class Format5 < LibBin::Structure
    class Key < LibBin::Structure
      uint16 :index
      uint16 :cp
      uint16 :cm0
      uint16 :cm1
    end
    float :p
    float :dp
    float :m0
    float :dm0
    float :m1
    float :dm1
    field :keys, Key, count: '..\records[__index]\num_keys'
  end
  
  # Format 6: Cubic hermit spline with quantization and
  # special half floats
  class Format6 < LibBin::Structure
    class Key < LibBin::Structure
      uint8 :index
      uint8 :cp
      uint8 :cm0
      uint8 :cm1
    end
    pghalf :p
    pghalf :dp
    pghalf :m0
    pghalf :dm0
    pghalf :m1
    pghalf :dm1
    register_field :keys, Key, count: '..\records[__index]\num_keys'
  end
  
  # Format 7: same as 6 with relative indices
  # Structure is exactly the same
  class Format7 < LibBin::Structure
    class Key < LibBin::Structure
      uint8 :index
      uint8 :cp
      uint8 :cm0
      uint8 :cm1
    end
    pghalf :p
    pghalf :dp
    pghalf :m0
    pghalf :dm0
    pghalf :m1
    pghalf :dm1
    register_field :keys, Key, count: '..\records[__index]\num_keys'
  end
  
  # Format 8: same as 6 but with a bigger index. This index is always store in big endian fashion
  class Format8 < LibBin::Structure
    class Key < LibBin::Structure
      uint16_be :index
      uint8 :cp
      uint8 :cm0
      uint8 :cm1
    end
    pghalf :p
    pghalf :dp
    pghalf :m0
    pghalf :dm0
    pghalf :m1
    pghalf :dm1
    register_field :keys, Key, count: '..\records[__index]\num_keys'
  end
  
  FORMATS = [nil, Format1, Format2, Format3, Format4, Format5, Format6, Format7, Format8]
  def format(i)
    FORMATS[i]
  end
  
  # register the tracks, they use relative offsets to the record position in the file
  # note that the type is dynamic and depends on the recod content, so we use the
  # sequence flag to tell libbin that the type and offset needs to be evaluated for
  # each repetition
  field :tracks, proc { format(records[__iterator].format) }, count: 'header\num_records',
        sequence: true, condition: proc { records[__iterator].format != 0 && records[__iterator].format != -1 },
        offset: proc { header.offset_records + Record.size * __iterator + records[__iterator].offset }
end
```

## Loading, Dumping, and Converting

Once a structure is defined, loading it is quite straight forward:
```ruby
require 'stringio'

# open a file in binary mode
File.open(File.join("test", "binary", "motion_be.bin"), "rb") do |f|
  # Load a big endian motion file.
  mot = MOT2File.load(f, endian: :big)
  # print the total number of keys in tracks:
  puts mot.records.collect(&:num_keys).reduce(:+)
  # write the file in little endian format
  str = StringIO.new.binmode
  MOT2File.dump(mot, str, endian: :little) # or mot.__dump(str, endian: :little)
  # compare the output to the reference file
  File.open(File.join("test", "binary", "motion_le.bin"), "rb") do |g|
    raise "Error!" unless str.string == g.read
  end
  # modifiying values is easy...
  mot.header.num_records = 1
  # ...but coherency must be maintained,
  # so usually you will need some helper function in you classes
  # to recompute the offsets and counts.
  
  # You can also create new instances of those classes and
  # Initialize the members yourself (or create an initialize
  # method to do that for you)
  header = MOT2File::Header.new
  header.id = "mot\x00".b
  # etc...
  
  # The tests contain more examples, or the bayonetta_tools, that
  # are mainly written using LibBin
end
```

## DSL & Reverse-Engineering Features

### Unions (`union` and `LibBin::Union`)

Use `union` for overlaid fields sharing the same bytes (replacing manual `pack`/`unpack` getters and setters):

```ruby
# Anonymous inline union — member accessors (offset, value) live directly on Record:
class Record < LibBin::Structure
  int16 :bone_index
  int8  :animation_track
  int8  :format
  int16 :num_keys
  union align: 4 do
    uint32 :offset
    float  :value
  end
end

rec = Record.new
rec.value = 1.0
rec.offset        # => 0x3f800000
Record.new.__size # => 12

# Or define a named/standalone union when you want an explicit field or reusable type:
class Variant < LibBin::Union
  uint32 :as_int
  float  :as_float
  uint8  :as_bytes, length: 4
end

class Entry < LibBin::Structure
  union :payload do
    uint32 :raw
    float  :scalar
  end
  field :extra, Variant
end
```

### Inline & Anonymous Structures (`struct` and nameless `field`)

Use `struct` to define inline nested structures (named or anonymous) — including inside `union` for multi-field union branches — and use nameless `field` (or `struct`/`union`) to embed shared definitions without an extra accessor indirection:

```ruby
class CommonHeader < LibBin::Structure
  uint16 :magic
  uint16 :version
end

# Anonymous struct inside a Union (C11 style)
class PointerPayload < LibBin::Union
  struct do
    uint32_le :pmclass
    uint16_le :pmenum
  end
  uint32_le :btype
end

# Factor shared layouts via nameless embedding, group optional fields anonymously,
# or declare named inline sub-structs:
class Packet < LibBin::Structure
  field CommonHeader                       # promotes :magic and :version directly onto Packet
  struct :meta do                          # named inline sub-structure (packet.meta.flags)
    uint32 :flags
  end
  struct condition: 'version >= 2' do      # conditional group with promoted accessors
    uint32 :extra_a
    uint32 :extra_b
  end
  field PointerPayload                     # promotes :pmclass, :pmenum, :btype onto Packet
end
```

### Tagged Dispatch (`choice`)

Use `choice` to select a field's type from a tag field, expression, or `Proc`:

```ruby
class SubBlock < LibBin::Structure
  uint32 :id
  uint32 :value
end

class Chunk < LibBin::Structure
  uint8 :kind
  choice :body, :kind, {
    0    => nil,        # absent (also skips offset seek if offset: is given)
    1    => :uint16,    # built-in type shorthand symbol
    2..3 => SubBlock,   # Range / === matcher
  }, default: :float, align: true
end
```

Supported type shorthands in `choice` and `Structure.resolve_type`: `:int8`, `:uint8`, `:int16`/`_le`/`_be`, `:uint16`/`_le`/`_be`, `:int32`/`_le`/`_be`, `:uint32`/`_le`/`_be`, `:int64`/`_le`/`_be`, `:uint64`/`_le`/`_be`, `:float`/`_le`/`_be`, `:double`/`_le`/`_be`, `:half`/`_le`/`_be`, `:pghalf`/`_le`/`_be`, `:string`, `:zstring`, `:utf16`, `:utf16_le`, `:utf16_be`.

### Layout Directives (`skip`, `align_to` / `pad_to`, `always_align`, `stride`)

Declare padding, mandatory alignment, or fixed record sizes without throwaway fields:

```ruby
class PaddedEntry < LibBin::Structure
  always_align 8        # always align this structure to an 8-byte boundary when embedded
  uint8  :tag
  skip   3, fill: 0xff  # skip 3 bytes on load (0xff-filled on dump, preserved on convert)
  uint16 :code
  pad_to 8              # align current offset up to an 8-byte boundary (alias for align_to)
  uint32 :value
  stride 16             # enforce fixed 16-byte record size (trailing bytes skipped/zero-padded)
end
```

### Configurable Null-Offset Sentinel (`null_offset:`)

By default `offset:` treats `0` as an absent/null pointer. Override it with `null_offset:` when `0` is a valid offset or when a format uses another sentinel such as `-1` or `0xffffffff`:

```ruby
class Table < LibBin::Structure
  uint32 :first_entry_offset
  int32  :optional_offset
  uint32 :first_entry, offset: 'first_entry_offset', null_offset: nil        # offset 0 is valid
  uint32 :optional,    offset: 'optional_offset',    null_offset: -1         # -1 means absent
end
```

### Bitfield Upgrades (`bit_order: :msb`, per-field `signed:`, strict booleans)

Bitfields support MSB-first console/PowerPC packing, per-field signedness, and strict 1-bit booleans (both `1` and `:bool` decode to `true`/`false`, default to `false` on `.new`, expose `flag?` predicates, and raise `TypeError` on non-boolean assignment; use `[1, :uint]` or `[1, :int]` for numeric 1-bit fields). Inline `bitfield :flags, :uint16, { ... }` and `enum :kind, :uint16, { ... }` declarations are also supported directly on `Structure`, and standalone `LibBin::Bitfield` / `LibBin::Enum` subclasses support `type`, `bit_order`, and `map` directly in class bodies:

```ruby
class PackedFlags < LibBin::Bitfield
  type :uint16
  bit_order :msb
  map visible: :bool, mode: 3, level: 12
end

class PackedVertexFlags < LibBin::Structure
  # DEC3N-style 10/10/10 signed normal with 2-bit flag MSB-first
  bitfield :normal_bits, :uint32, {
    pad: 2,
    z:   { bits: 10, signed: true },
    y:   { bits: 10, signed: true },
    x:   { bits: 10, signed: true }
  }, bit_order: :msb

  # Per-field booleans and mixed signed/unsigned bit slices
  bitfield :flags, :uint16, {
    visible: :bool,
    lod:     3,
    bias:    { bits: 4, signed: true },
    locked:  { type: :bool }
  }
end
# pkt.flags.visible? => false
```

### Strings (`zstring`, `trim: true`, `utf16` / `utf16_le` / `utf16_be`)

```ruby
class AssetHeader < LibBin::Structure
  zstring  :name, 16               # fixed 16-byte buffer, trimmed at first NUL (shorthand for trim: true)
  zstring  :comment                # variable-length NUL-terminated string (strips trailing NUL)
  utf16_le :title, 12              # fixed 12 code units (24 bytes), NUL-trimmed UTF-16LE <-> UTF-8
  utf16_be :subtitle               # NUL-terminated UTF-16BE <-> UTF-8
end
```

### Buffers & Non-Seekable Streams

`Structure.{load,dump,convert}` directly fast-path `String`, `StringIO`, and `IO::Buffer`, and track byte offsets across sequential non-seekable streams (`IO.pipe`, `Zlib::GzipReader`/`GzipWriter`, or minimal `read`/`write` objects) — including `align:`, `align_to`, `skip`, and `stride`:

```ruby
  # Load directly from an ASCII-8BIT String or IO::Buffer, or dump into a String:
  obj = AssetHeader.load(bytes, endian: :little)
  out = "".b
  AssetHeader.dump(obj, out, endian: :little)

  # Load from an explicit slice window without allocating a StringIO wrapper:
  slice_obj = AssetHeader.load(bytes, offset: 64, limit: 128)

  # Stream sequentially through Zlib::GzipReader / IO.pipe:
  Zlib::GzipReader.open("packet.bin.gz") { |gz| PaddedEntry.load(gz, endian: :little) }
```

### Keyword APIs, `3.0.0` Features, Class Endianness, Enum Bitfields & Extended Floats

All `.load`, `.dump`, `.convert`, `.size`, and `.shape` methods (`Structure`, `Union`, `Enum`, `Bitfield`, and scalars) accept uniform keyword arguments (`endian:` `:little`/`:big`, `input_endian:`/`output_endian:`, `length:`, `offset:`, `limit:`, `parent:`, `index:`, `previous_offset:`, `kind:`), direct binary `String` inputs, and `length: :eof` bulk/leaf fast paths:

```ruby
class Kind < LibBin::Enum
  type :uint8
  map foo: 1, bar: 2
end

class Packet < LibBin::Structure
  endian :little                        # inherited by subclasses & inline struct/union

  uint32 :magic, expect: "MAG\x00".b
  bitfield :flags, :uint16, {
    kind:   [4, Kind],                  # enum-typed bitfield subfield
    active: :bool
  }
  enum     :mode, :uint16, { fast: 0, safe: 1 } # inline Enum DSL
  bitfield :opts, :uint8,  { flag: 1, tag: 7 }  # inline Bitfield DSL
  uint16 :payload_size
  struct :payload, byte_size: :payload_size do
    zstring :name, :eof                 # NUL-trimmed or terminated at payload_size boundary
    uint16  :items, length: :eof        # read remaining bytes inside byte_size window
  end
  float80_le  :precision80              # decoded as BigDecimal
  float128_le :precision128             # decoded as BigDecimal
  borland48   :pascal48                 # decoded as Float
end
```

### Reverse-Engineering Layout Inspection (`DataShape`)

Inspect field spans, unmapped byte gaps, and overlapping fields directly from `__shape`:

```ruby
shape = obj.__shape
shape.leaves(include_padding: true)  # flat list of DataShape::Span(path, range, padding)
shape.gaps(total_size: 32)           # uncovered byte Ranges (respecting stride/padding)
shape.overlaps                       # DataShape::Overlap ranges for colliding fields

puts shape.to_table(max_depth: 2, collapse_arrays: true)
# Start   End     Size  Field    Notes
# ------  ------  ----  -------  -----
# 0x0000  0x0000     1  tag
# 0x0001  0x0003     3  __pad_1  <PAD>
# 0x0004  0x0005     2  code
# 0x0006  0x0007     2  __pad_3  <PAD>
# 0x0008  0x000b     4  value
# 0x000c  0x000f     4  <GAP>
# Total: 16 bytes | Gaps: 1 (4 bytes) | Overlaps: 0
```

### Structured Exceptions & Concurrency (`LibBin::Error`, Fiber / Ractor Safety)

`LibBin` raises structured subclasses of `LibBin::Error < RuntimeError` (`LibBin::EOFError`, `LibBin::ValidationError`, `LibBin::AlignmentError`) carrying `#structure`, `#field`, `#offset`, and `#index` of the innermost failing frame. `LibBin.default_endian` and `LibBin.output` are Fiber-local (scoped cleanly via `LibBin.with_endian` / `LibBin.with_output`), and the C extension supports Ruby GC compaction and parallel `Ractor` execution:

```ruby
LibBin.with_endian(:little) do
  LibBin.with_output(nil) do # silence frame trace output if handling programmatically
    begin
      Chunk.load("\x01\x00".b)
    rescue LibBin::EOFError => e
      warn "#{e.structure}##{e.field} at offset=#{e.offset} (index=#{e.index.inspect}): #{e.message}"
    end
  end
end
```
