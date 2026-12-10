require 'stringio'
require_relative 'data_shape'
require_relative 'ext_floats'

module LibBin

  # @abstract This class is used to describe a binary data structure
  # composed of different fields.
  class Structure

    # @!parse
    #   # Field class that is instantiated to describe a structure field.
    #   class Field
    #     attr_reader :name
    #     attr_reader :type
    #     attr_reader :length
    #     attr_reader :count
    #     attr_reader :offset
    #     attr_reader :condition
    #     attr_reader :align
    #     attr_reader :expect
    #     attr_reader :byte_size
    #
    #     # @method relative_offset?
    #     # Returns +true+ if the field offset should be relative to its parent.
    #     # @return [Boolean] field offset is relative
    #
    #     # @method sequence?
    #     # Returns +true+ if the field is a sequence
    #     # @return [Boolean] field is a sequence
    #   end

    def self.resolve_align(type, align)
      if type.respond_to?(:always_align) && type.always_align
        al = type.align
        align = align.kind_of?(Integer) && align >= al ? align : al
      end
      if align == true
        # Automatic alignment not supported for dynamic types
        raise LibBin::AlignmentError, "alignment is unsupported for dynamic types" unless type.respond_to?(:align)
        align = type.align
      elsif align
        if !align.kind_of?(Integer) || align <= 0 || (align - 1) & align != 0
          raise LibBin::AlignmentError, "alignment must be a power of 2"
        end
      end
      align
    end
    private_class_method :resolve_align

    FIELD_TYPE_UNSET = Object.new.freeze
    private_constant :FIELD_TYPE_UNSET

    # @!visibility private
    def self.__promoted_accessors
      list = []
      seen = {}
      @fields.each do |f|
        next unless f.name
        fname = f.name.to_sym
        if fname.to_s.match?(/\A__(?:anon|union)_\d+\z/) && f.type.is_a?(Class) && f.type < Structure
          f.type.__promoted_accessors.each do |m|
            next if seen[m]
            seen[m] = true
            list << m
          end
        elsif !seen[fname]
          seen[fname] = true
          list << fname
        end
      end
      list
    end

    def self.promote_embedded_accessors(hidden_name, klass)
      ivar = :"@#{hidden_name}"
      klass.__promoted_accessors.each do |mname|
        msetter = :"#{mname}="
        define_method(mname) do
          sub = instance_variable_get(ivar)
          sub.nil? ? nil : sub.public_send(mname)
        end
        define_method(msetter) do |val|
          sub = instance_variable_get(ivar) || instance_variable_set(ivar, klass.new)
          sub.public_send(msetter, val)
        end
      end
    end
    private_class_method :promote_embedded_accessors

    # Must stay in the same file as `attr_accessor name` inside `Structure.field`
    # so `is_default_accessor_method` recognizes default C ivar fast-path accessors.
    __set_data_types_file(__FILE__)

    # Define a new field in the structure (or embed an anonymous {Structure}/{Union}
    # when given a single class argument).
    # @param name [Symbol, String, Class, nil] field name, or embedded class
    # @param type [Class, String, Proc] the type of the field, as a Class, or
    #   as a String or Proc that will be evaluated in the context of the
    #   {Structure} instance.
    # @param length [Integer, String, Proc] if given, consider the field a
    #   vector of the type.
    # @param count [Integer, String, Proc] if given, consider the field repeated
    #   +count+ times.
    # @param offset [Integer, String, Proc] stream offset (absolute, or relative to +parent+).
    # @param sequence [Boolean] if true, +type+, +length+, +offset+, and
    #   +condition+ are evaluated for each repetition.
    # @param condition [String, Proc] predicate controlling field presence.
    # @param relative_offset [Boolean] consider +offset+ relative to +parent+.
    # @param align [Boolean, Integer] alignment requirement (power of 2, or +true+ for type alignment).
    # @param expect [Proc, Object] validator proc or expected equality value.
    # @param null_offset [Integer, false, nil] offset sentinel treated as absent (default +0+).
    # @param byte_size [Integer, String, Proc, nil] bounded byte window size for reading/writing the field.
    # @return self
    def self.field(name, type = FIELD_TYPE_UNSET, length: nil, count: nil, offset: nil,
                   sequence: false, condition: nil, relative_offset: false,
                   align: false, expect: nil, null_offset: 0, byte_size: nil)
      if type.equal?(FIELD_TYPE_UNSET)
        if name.is_a?(Class) && name < LibBin::Structure
          type = name
          name = nil
        else
          raise ArgumentError, "wrong number of arguments (given 1, expected 2)"
        end
      end

      if name.nil? && type.is_a?(Class) && type < LibBin::Structure
        if count || length
          raise ArgumentError, "anonymous embedded structure/union cannot have count or length"
        end
        hidden = (type <= LibBin::Union) ? :"__union_#{@fields.length}" : :"__anon_#{@fields.length}"
        align = resolve_align(type, align)
        set_fields_array(@fields + [Field::new(hidden, type, nil, nil, offset, sequence,
                                               condition, relative_offset, align, expect,
                                               null_offset, byte_size)])
        attr_accessor hidden
        promote_embedded_accessors(hidden, type)
        return self
      end

      align = resolve_align(type, align)
      set_fields_array(@fields + [Field::new(name, type, length, count, offset, sequence,
                                             condition, relative_offset, align, expect,
                                             null_offset, byte_size)])
      if name
        attr_accessor name
      else
        Structure.__bump_override_gen
      end
      self
    end

    class << self
      alias register_field field
    end

    # @!parse
    #   # @abstract Parent class for scalars
    #   class Scalar
    #   end

    # @!macro attach
    #   @!parse
    #     # $4
    #     class $1 < Scalar
    #       # @method align
    #       #   @scope class
    #       #   Returns the alignment of {$1}.
    #       #   @return [Integer] the byte boundary to align the type to.
    #       # @method shape(value = nil, previous_offset: 0, kind: DataShape, length: nil, parent: nil, index: nil)
    #       #   @scope class
    #       #   Returns the shape of a field of type {$1}
    #       #   @param value [Object] ignored.
    #       #   @param previous_offset [Integer] start of the shape.
    #       #   @param kind [Class] shape class. Will be instantiated through
    #       #     new with the +previous_offset+ and <tt>previous_offset + sizeof($3) * length - 1</tt>.
    #       #   @param length [Integer] if given, the length of the vector. Else
    #       #     the length is considered to be 1.
    #       #   @param parent [Structure] ignored.
    #       #   @param index [Integer] ignored.
    #       #   @return [kind] a new instance of +kind+
    #       # @method size(value = nil, previous_offset: 0, length: nil, parent: nil, index: nil)
    #       #   @scope class
    #       #   Returns the size of a field of type {$1}.
    #       #   @param value [Object] ignored.
    #       #   @param previous_offset [Integer] ignored.
    #       #   @param length [Integer] if given, the length of the vector. Else
    #       #     the length is considered to be 1.
    #       #   @param parent [Structure] ignored.
    #       #   @param index [Integer] ignored.
    #       #   @return [Integer] the type <tt>sizeof($3) * length</tt>.
    #       # @method load(input, endian: nil, length: nil, offset: nil, limit: nil, parent: nil, index: nil)
    #       #   @scope class
    #       #   Load a field of type {$1} from +input+, and return it.
    #       #   @param input [IO, String, StringIO, IO::Buffer] the stream or buffer to load from.
    #       #   @param endian [:little, :big, nil] the endianness of +input+ (defaults to {LibBin.default_endian}).
    #       #   @param length [Integer, :eof, nil] vector element count, +:eof+, or +nil+ for scalar.
    #       #   @param offset [Integer, nil] optional byte offset to seek/slice before loading.
    #       #   @param limit [Integer, nil] optional hard byte limit enforced for the read.
    #       #   @param parent [Structure] optional parent context.
    #       #   @param index [Integer] ignored.
    #       #   @return [Numeric, Array<Numeric>] the Ruby representation of the
    #       #     type, or the Array representation of the vector if +length+
    #       #     was specified
    #       # @method dump(value, output, endian: nil, length: nil, parent: nil, index: nil)
    #       #   @scope class
    #       #   Dump a field of class {$1} to +output+.
    #       #   @param value [Numeric, Array<Numeric>] the Ruby representation
    #       #     of the type, or the Array representation of the vector if
    #       #     +length+ is specified.
    #       #   @param output [IO, String, StringIO, IO::Buffer] the stream or buffer to dump to.
    #       #   @param endian [:little, :big, nil] the endianness of +output+ (defaults to {LibBin.default_endian}).
    #       #   @param length [Integer, nil] if given, the length of the vector. Else
    #       #     the length is considered to be 1.
    #       #   @param parent [Structure] optional parent context.
    #       #   @param index [Integer] ignored.
    #       #   @return [nil]
    #       # @method convert(input, output, input_endian: nil, output_endian: nil, length: nil, parent: nil, index: nil)
    #       #   @scope class
    #       #   Convert a field of class {$1} by loading it from +input+ and
    #       #   dumping it to +output+. Returns the loaded field.
    #       #   @param input [IO, String, StringIO, IO::Buffer] the stream or buffer to load from.
    #       #   @param output [IO, String, StringIO, IO::Buffer] the stream or buffer to dump to.
    #       #   @param input_endian [:little, :big, nil] the endianness of +input+.
    #       #   @param output_endian [:little, :big, nil] the endianness of +output+ (defaults to opposite of input).
    #       #   @param length [Integer, :eof, nil] if given, the length of the vector. Else
    #       #     the length is considered to be 1.
    #       #   @param parent [Structure] optional parent context.
    #       #   @param index [Integer] ignored.
    #       #   @return [Numeric, Array<Numeric>] the Ruby representation of the
    #       #     type, or the Array representation of the vector if +length+
    #       #     was specified
    #     end
    #   @!method $2 method_signature(name, length: nil, count: nil, offset: nil, sequence: false, condition: nil, relative_offset: false, align: false)
    #     @!scope class
    #     Create a new field of type {$1} and name +name+. See {field} for options.
    #     @return self
    #
    def self.define_scalar_constructor(klassname, name, _mapped_type, _description)
      klass = const_get(klassname)
      LibBin.const_set(klassname, klass) unless LibBin.const_defined?(klassname, false)
      define_singleton_method(name) do |field_name, **opts|
        self.field(field_name, klass, **opts)
      end
    end
    private_class_method :define_scalar_constructor

    # @!group Scalars
    define_scalar_constructor "Int8", :int8, :int8_t, "A signed 8 bit integer"
    define_scalar_constructor "UInt8", :uint8, :uint8_t, "An unsigned 8 bit integer"
    define_scalar_constructor "Int16", :int16, :int16_t, "A signed 16 bit integer"
    define_scalar_constructor "Int16_LE", :int16_le, :int16_t, "A signed little endian 16 bit integer"
    define_scalar_constructor "Int16_BE", :int16_be, :int16_t, "A signed big endian 16 bit integer"
    define_scalar_constructor "UInt16", :uint16, :uint16_t, "An unsigned 16 bit integer"
    define_scalar_constructor "UInt16_LE", :uint16_le, :uint16_t, "An unsigned little endian 16 bit integer"
    define_scalar_constructor "UInt16_BE", :uint16_be, :uint16_t, "An unsigned big endian 16 bit integer"
    define_scalar_constructor "Int32", :int32, :int32_t, "A signed 32 bit integer"
    define_scalar_constructor "Int32_LE", :int32_le, :int32_t, "A signed little endian 32 bit integer"
    define_scalar_constructor "Int32_BE", :int32_be, :int32_t, "A signed big endian 32 bit integer"
    define_scalar_constructor "UInt32", :uint32, :uint32_t, "An unsigned 32 bit integer"
    define_scalar_constructor "UInt32_LE", :uint32_le, :uint32_t, "An unsigned little endian 32 bit integer"
    define_scalar_constructor "UInt32_BE", :uint32_be, :uint32_t, "An unsigned big endian 32 bit integer"
    define_scalar_constructor "Int64", :int64, :int64_t, "A signed 64 bit integer"
    define_scalar_constructor "Int64_LE", :int64_le, :int64_t, "A signed little endian 64 bit integer"
    define_scalar_constructor "Int64_BE", :int64_be, :int64_t, "A signed big endian 64 bit integer"
    define_scalar_constructor "UInt64", :uint64, :uint64_t, "An unsigned 64 bit integer"
    define_scalar_constructor "UInt64_LE", :uint64_le, :uint64_t, "An unsigned little endian 64 bit integer"
    define_scalar_constructor "UInt64_BE", :uint64_be, :uint64_t, "An unsigned big endian 64 bit integer"
    define_scalar_constructor "Flt", :float, :float, "A single precision floating point scalar"
    define_scalar_constructor "Flt_LE", :float_le, :float, "A single precision little endian floating point scalar"
    define_scalar_constructor "Flt_BE", :float_be, :float, "A single precision big endian floating point scalar"
    define_scalar_constructor "Double", :double, :double, "A double precision floating point scalar"
    define_scalar_constructor "Double_LE", :double_le, :double, "A double precision little endian floating point scalar"
    define_scalar_constructor "Double_BE", :double_be, :double, "A double precision big endian floating point scalar"
    define_scalar_constructor "Half", :half, :half, "A half precision floating point scalar"
    define_scalar_constructor "Half_LE", :half_le, :half, "A half precision little endian floating point scalar"
    define_scalar_constructor "Half_BE", :half_be, :half, "A half precision big endian floating point scalar"
    define_scalar_constructor "PGHalf", :pghalf, :pghalf, "A half precision floating point scalar as used by PlatinumGames in certain formats"
    define_scalar_constructor "PGHalf_LE", :pghalf_le, :pghalf, "A half precision little endian floating point scalar as used by PlatinumGames in certain formats"
    define_scalar_constructor "PGHalf_BE", :pghalf_be, :pghalf, "A half precision big endian floating point scalar as used by PlatinumGames in certain formats"
    define_scalar_constructor "Borland48", :borland48, :borland48, "A Borland/Turbo Pascal 48-bit real scalar"
    define_scalar_constructor "Borland48_LE", :borland48_le, :borland48, "A little endian Borland/Turbo Pascal 48-bit real scalar"
    define_scalar_constructor "Borland48_BE", :borland48_be, :borland48, "A big endian Borland/Turbo Pascal 48-bit real scalar"
    define_scalar_constructor "Float80", :float80, :float80, "An 80-bit IEEE extended precision floating point scalar"
    define_scalar_constructor "Float80_LE", :float80_le, :float80, "A little endian 80-bit IEEE extended precision floating point scalar"
    define_scalar_constructor "Float80_BE", :float80_be, :float80, "A big endian 80-bit IEEE extended precision floating point scalar"
    define_scalar_constructor "Float128", :float128, :float128, "A 128-bit IEEE quadruple precision floating point scalar"
    define_scalar_constructor "Float128_LE", :float128_le, :float128, "A little endian 128-bit IEEE quadruple precision floating point scalar"
    define_scalar_constructor "Float128_BE", :float128_be, :float128, "A big endian 128-bit IEEE quadruple precision floating point scalar"

    # @!parse
    #   # A string type, can be NULL terminated or have an arbitrary length.
    #   class Str < Scalar
    #   end

    # Create a new field of type {Str} (or {ZStr} if +trim: true+) and name +name+. See {field} for options.
    # @return self
    def self.string(field_name, length = nil, trim: false, **opts)
      self.field(field_name, trim ? ZStr : Str, length: length, **opts)
    end

    # Create a new field of type {ZStr} (NUL-terminated or NUL-trimmed string) and name +name+. See {field} for options.
    # @return self
    def self.zstring(field_name, length = nil, **opts)
      self.field(field_name, ZStr, length: length, **opts)
    end

    FILL_CLASS_CACHES = { Skip => {}, AlignTo => {} }.freeze
    private_constant :FILL_CLASS_CACHES

    def self.fill_class_for(base, fill)
      raise ArgumentError, "fill must be an Integer in 0..255: #{fill.inspect}" unless fill.is_a?(Integer) && fill >= 0 && fill <= 255
      return base if fill == 0

      FILL_CLASS_CACHES[base][fill] ||= Class.new(base) { |c| c.instance_variable_set(:@fill, fill) }
    end
    private_class_method :fill_class_for

    # Skip +length+ bytes without declaring a named field.
    # @param length [Integer, String, Proc] number of bytes to skip / zero-fill
    # @param fill [Integer] fill byte used on dump (0..255)
    # @return self
    def self.skip(length, fill: 0, **opts)
      klass = Structure.send(:fill_class_for, Skip, fill)
      self.field(nil, klass, length: length, **opts)
    end

    # Pad or skip to the next +alignment+ byte boundary (power of 2).
    # @param alignment [Integer] byte boundary (must be a positive power of 2)
    # @param fill [Integer] fill byte used on dump (0..255)
    # @return self
    def self.align_to(alignment, fill: 0, condition: nil)
      unless alignment.kind_of?(Integer) && alignment > 0 && (alignment - 1) & alignment == 0
        raise LibBin::AlignmentError, "alignment must be a power of 2"
      end
      klass = Structure.send(:fill_class_for, AlignTo, fill)
      self.field(nil, klass, length: alignment, condition: condition)
    end

    class << self
      alias pad_to align_to
    end

    %w[Str ZStr Skip AlignTo].each do |cname|
      LibBin.const_set(cname, const_get(cname)) unless LibBin.const_defined?(cname, false)
    end

  end
end

require_relative 'utf16'
require_relative 'enum'
require_relative 'bitfield'
require_relative 'union'

module LibBin
  class Structure

    CHOICE_UNSET = Object.new.freeze
    private_constant :CHOICE_UNSET

    # Shorthand symbol mapping for built-in types used by {choice} and {resolve_type}.
    TYPE_MAP = {
      int8: Int8, uint8: UInt8,
      int16: Int16, int16_le: Int16_LE, int16_be: Int16_BE,
      uint16: UInt16, uint16_le: UInt16_LE, uint16_be: UInt16_BE,
      int32: Int32, int32_le: Int32_LE, int32_be: Int32_BE,
      uint32: UInt32, uint32_le: UInt32_LE, uint32_be: UInt32_BE,
      int64: Int64, int64_le: Int64_LE, int64_be: Int64_BE,
      uint64: UInt64, uint64_le: UInt64_LE, uint64_be: UInt64_BE,
      float: Flt, float_le: Flt_LE, float_be: Flt_BE,
      double: Double, double_le: Double_LE, double_be: Double_BE,
      half: Half, half_le: Half_LE, half_be: Half_BE,
      pghalf: PGHalf, pghalf_le: PGHalf_LE, pghalf_be: PGHalf_BE,
      borland48: Borland48, borland48_le: Borland48_LE, borland48_be: Borland48_BE,
      float80: Float80, float80_le: Float80_LE, float80_be: Float80_BE,
      float128: Float128, float128_le: Float128_LE, float128_be: Float128_BE,
      string: Str, zstring: ZStr,
      utf16: UTF16, utf16_le: UTF16_LE, utf16_be: UTF16_BE
    }.freeze

    # Resolve a type class or shorthand symbol (or nil) to a LibBin type or nil.
    def self.resolve_type(t)
      return nil if t.nil?
      return TYPE_MAP.fetch(t) { raise ArgumentError, "unknown LibBin type symbol: #{t.inspect}" } if t.is_a?(Symbol)
      t
    end

    # Declare a field whose type is selected dynamically based on +tag+.
    # @param name [Symbol, String] name of the field
    # @param tag [Symbol, String, Proc] discriminator field name, path expression, or Proc
    # @param cases [Hash] mapping of discriminator values (or === matchers such as Range) to types or nil
    # @param default [Class, Symbol, nil] fallback type when +tag+ does not match +cases+
    # @return self
    def self.choice(name, tag, cases, default: CHOICE_UNSET, condition: nil, align: false, **opts)
      eval_tag =
        case tag
        when Symbol
          sym = tag
          proc { send(sym) }
        when String
          __preprocess_expression(tag)
        when Proc
          tag
        else
          raise ArgumentError, "choice tag must be a Symbol, String, or Proc (got #{tag.inspect})"
        end

      exact_cases = {}
      match_cases = []
      cases.each do |k, v|
        rt = resolve_type(v)
        if k.is_a?(Range) || k.is_a?(Proc) || k.is_a?(Module) || k.is_a?(Regexp)
          match_cases << [k, rt]
        else
          exact_cases[k] = rt
        end
      end
      resolved_default = default.equal?(CHOICE_UNSET) ? CHOICE_UNSET : resolve_type(default)

      resolver = lambda do |obj|
        tv = obj.instance_exec(&eval_tag)
        if exact_cases.key?(tv)
          exact_cases[tv]
        elsif (found = match_cases.find { |matcher, _| matcher === tv })
          found[1]
        elsif !resolved_default.equal?(CHOICE_UNSET)
          resolved_default
        else
          raise LibBin::Error, "no matching choice case for #{name}: #{tv.inspect}"
        end
      end

      all_types = exact_cases.values + match_cases.map(&:last)
      all_types << resolved_default unless resolved_default.equal?(CHOICE_UNSET)
      has_nil_branch = all_types.any?(&:nil?)

      resolved_align =
        if align == true
          non_nil = all_types.compact
          if non_nil.empty? || !non_nil.all? { |t| t.respond_to?(:align) }
            raise LibBin::AlignmentError, "alignment is unsupported for dynamic types"
          end
          m = non_nil.map(&:align).max || 0
          m > 0 ? m : false
        else
          align
        end

      combined_condition =
        if has_nil_branch
          user_cond = condition.is_a?(String) ? __preprocess_expression(condition) : condition
          proc do
            ok = user_cond.is_a?(Proc) ? instance_exec(&user_cond) : (user_cond.nil? || user_cond)
            ok && !resolver.call(self).nil?
          end
        else
          condition
        end

      self.field(name, proc { resolver.call(self) }, condition: combined_condition, align: resolved_align, **opts)
    end

    def self.define_embedded_type(name_or_klass, base_klass, error_msg, strict_subclass, **opts, &block)
      if block
        name = name_or_klass
        parent_endian = defined?(@__endian) ? @__endian : nil
        klass = Class.new(base_klass)
        klass.instance_variable_set(:@__endian, parent_endian) unless parent_endian.nil?
        klass.class_eval(&block)
      elsif name_or_klass.is_a?(Class) &&
            (strict_subclass ? name_or_klass < base_klass : name_or_klass <= base_klass)
        name = nil
        klass = name_or_klass
      else
        raise ArgumentError, error_msg
      end
      self.field(name, klass, **opts)
    end
    private_class_method :define_embedded_type

    # Define an inline sub-structure field (when +name_or_klass+ is a Symbol/String),
    # or an anonymous embedded structure (when +name_or_klass+ is +nil+ or a {Structure} class).
    # @return self
    def self.struct(name_or_klass = nil, **opts, &block)
      define_embedded_type(name_or_klass, LibBin::Structure,
                           "struct requires a block or a LibBin::Structure subclass", true, **opts, &block)
    end

    # Define a union field (when +name_or_klass+ is a Symbol/String),
    # or an anonymous embedded union (when +name_or_klass+ is +nil+ or a {Union} class).
    # @return self
    def self.union(name_or_klass = nil, **opts, &block)
      define_embedded_type(name_or_klass, LibBin::Union,
                           "union requires a block or a LibBin::Union subclass", false, **opts, &block)
    end

  end
end
