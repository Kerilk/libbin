require "libbin_c"

require_relative 'libbin/version'
require_relative 'libbin/data_types'

# Container module, handles the global state default endianness and error output.
module LibBin

  DEFAULT_ENDIAN = ([0x12345678].pack("i") == "\x12\x34\x56\x78" ? :big : :little).freeze
  OUTPUT_SILENT = :__libbin_output_silent
  private_constant :DEFAULT_ENDIAN, :OUTPUT_SILENT

  if Fiber.respond_to?(:[])
    def self.fiber_local_get(key)
      Fiber[key]
    end

    def self.fiber_local_set(key, val)
      Fiber[key] = val
    end
  else
    def self.fiber_local_get(key)
      Thread.current[key]
    end

    def self.fiber_local_set(key, val)
      Thread.current[key] = val
    end
  end
  private_class_method :fiber_local_get, :fiber_local_set

  # Returns the current Fiber-local default endianness (+:little+ or +:big+).
  def self.default_endian
    val = fiber_local_get(:libbin_endian)
    val.nil? ? DEFAULT_ENDIAN : val
  end

  # Sets the current Fiber-local default endianness (+:little+, +:big+, or +nil+ to reset to host).
  def self.default_endian=(val)
    case val
    when :little, :big, nil
      fiber_local_set(:libbin_endian, val)
    else
      raise ArgumentError, "endian must be :little, :big, or nil (got #{val.inspect})"
    end
    val
  end

  # Returns the current Fiber-local error output stream (defaults to +$stderr+).
  def self.output
    val = fiber_local_get(:libbin_output)
    return $stderr if val.nil?
    return nil if val.equal?(OUTPUT_SILENT)
    val
  end

  # Sets the current Fiber-local error output stream (+nil+ silences reporting).
  def self.output=(val)
    stored = val.nil? ? OUTPUT_SILENT : (val.equal?($stderr) ? nil : val)
    fiber_local_set(:libbin_output, stored)
    val
  end

  # Temporarily overrides {LibBin.default_endian} for the duration of the given block.
  def self.with_endian(endian)
    prev = fiber_local_get(:libbin_endian)
    self.default_endian = endian
    yield
  ensure
    fiber_local_set(:libbin_endian, prev)
  end

  # Temporarily overrides {LibBin.output} for the duration of the given block.
  def self.with_output(io)
    prev = fiber_local_get(:libbin_output)
    self.output = io
    yield
  ensure
    fiber_local_set(:libbin_output, prev)
  end

  # Resolves and validates an endianness option (+:little+, +:big+, or +nil+ for {default_endian}).
  # @param endian [:little, :big, nil]
  # @return [:little, :big]
  def self.resolve_endian(endian = nil)
    e = endian.nil? ? default_endian : endian
    case e
    when :little, :big then e
    else
      raise ArgumentError, "endian must be :little, :big, or nil (got #{endian.inspect})"
    end
  end

  # Base exception raised for binary parsing, validation, alignment, and layout errors.
  class Error < RuntimeError
    attr_reader :structure, :field, :offset, :index

    def initialize(message = nil, structure: nil, field: nil, offset: nil, index: nil)
      @structure = structure
      @field = field
      @offset = offset
      @index = index
      super(message)
    end
  end

  # @!parse
  #   # Raised when reading or skipping past the end of an input stream or buffer.
  #   class EOFError < Error; end
  #
  #   # Raised when an +expect:+ assertion fails during load, dump, or convert.
  #   class ValidationError < Error; end
  #
  #   # Raised when an alignment constraint is invalid (e.g. non-power-of-two).
  #   class AlignmentError < Error; end

  class Structure

    def self.set_fields_array(arr)
      frozen = arr.dup.freeze
      if defined?(Ractor) && frozen.all? { |f| Ractor.shareable?(f) }
        Ractor.make_shareable(frozen)
      end
      @fields = frozen
    end
    private_class_method :set_fields_array

    set_fields_array([])

    # @!parse
    #   attr_reader :__parent
    #   attr_reader :__index
    #   attr_reader :__position
    #   attr_reader :__cur_position
    #   attr_reader :__input
    #   attr_reader :__output
    #   attr_reader :__input_endian
    #   attr_reader :__output_endian
    #   attr_reader :__iterator
    #
    #   # @method __dump_fields
    #   # Dump fields according to the internal state of +self+
    #   # @return [Structure] self

    # @!visibility private
    def inspect
      to_s
    end

    # @!visibility private
    def self.inherited(subclass)
      subclass.send(:set_fields_array, @fields ? @fields : [])
      subclass.instance_variable_set(:@stride, defined?(@stride) ? @stride : nil)
      subclass.instance_variable_set(:@__endian, defined?(@__endian) ? @__endian : nil)
    end

    # @!visibility private
    def self.include(*mods)
      res = super
      __bump_override_gen
      res
    end

    # @!visibility private
    def self.prepend(*mods)
      res = super
      __bump_override_gen
      res
    end

    # @!visibility private
    def self.extend(*mods)
      res = super
      __bump_override_gen
      res
    end

    # Returns the size of the structure
    # @param previous_offset [Integer] position in the stream
    # @param parent [Structure] if given, parent structure
    # @param index [Integer] index if part of a repeated field inside parent
    # @return [Integer] size of the structure
    def __size(previous_offset: 0, parent: nil, index: nil)
      __shape(previous_offset: previous_offset, parent: parent, index: index, kind: DataRange).size
    end

    # Returns the alignement of the structure
    # @return [Integer] alignment of the structure
    def self.align
      return @always_align if @always_align
      align = @fields.collect(&:align).select { |v| v }.max
      align = 0 unless align
      align
    end

    ALWAYS_ALIGN_UNSET = Object.new.freeze
    private_constant :ALWAYS_ALIGN_UNSET

    # Get or set whether this structure always aligns to its alignment boundary.
    # @param val [true, Integer, false, nil] if +true+, uses the fields' maximum alignment;
    #   an Integer power of 2 sets an explicit alignment; +false+/+nil+ disables it.
    # @return [Integer, false, nil, self] current setting when called with no arguments, or +self+ when setting.
    def self.always_align(val = ALWAYS_ALIGN_UNSET)
      return (defined?(@always_align) ? @always_align : nil) if val.equal?(ALWAYS_ALIGN_UNSET)
      self.always_align = val
      self
    end

    # Set the structure as needing to always be aligned.
    # @param align [true, Integer, false, nil] if true use the fields' maximum alignment
    # @return align
    def self.always_align=(align)
      if align == true
        @always_align = @fields.collect(&:align).select { |v| v }.max || 0
      else
        if align && (!align.kind_of?(Integer) || align <= 0 || (align - 1) & align != 0)
          raise LibBin::AlignmentError, "alignment must be a power of 2"
        end
        @always_align = align
      end
      align
    end

    STRIDE_UNSET = Object.new.freeze
    private_constant :STRIDE_UNSET

    # Set or get the minimum fixed stride (byte size) for the structure.
    # @param val [Integer, String, Proc, nil] fixed byte stride or expression
    # @return [Integer, Proc, nil]
    def self.stride(val = STRIDE_UNSET)
      return (defined?(@stride) ? @stride : nil) if val.equal?(STRIDE_UNSET)
      self.stride = val
      self
    end

    # Set the fixed stride (byte size) for the structure.
    # @param val [Integer, String, Proc, nil] fixed byte stride or expression
    # @return [Integer, Proc, nil]
    def self.stride=(val)
      case val
      when nil
        @stride = nil
      when Integer
        raise ArgumentError, "stride must be positive: #{val}" if val <= 0
        @stride = val
      when String
        @stride = __preprocess_expression(val)
      when Proc
        @stride = val
      else
        raise TypeError, "stride must be an Integer, String, Proc, or nil"
      end
      Structure.__bump_override_gen
      val
    end

    ENDIAN_UNSET = Object.new.freeze
    private_constant :ENDIAN_UNSET

    # Set or get the default endianness for this structure class and subclasses.
    # @param val [:little, :big, nil] endianness symbol, or nil to inherit LibBin.default_endian
    # @return [self, :little, :big, nil]
    def self.endian(val = ENDIAN_UNSET)
      if val.equal?(ENDIAN_UNSET)
        return nil unless defined?(@__endian) && !@__endian.nil?
        return @__endian ? :big : :little
      end
      self.endian = val
      self
    end

    # Set the default endianness for this structure class and subclasses.
    # @param val [:little, :big, nil] endianness symbol, or nil to inherit LibBin.default_endian
    # @return [:little, :big, nil]
    def self.endian=(val)
      case val
      when :little
        @__endian = false
      when :big
        @__endian = true
      when nil
        @__endian = nil
      else
        raise ArgumentError, "endian must be :little, :big, or nil (got #{val.inspect})"
      end
      val
    end

    # Return +true+ for big-endian, +false+ for little-endian, or +nil+ if unset.
    # @return [Boolean, nil]
    def self.endian_big
      defined?(@__endian) ? @__endian : nil
    end

    class << self
      alias set_always_align always_align=
      attr_reader :fields
    end

    # Returns the size of a structure
    # @param value [Structure,Array<Structure>,nil] field or array of field to get the size of
    # @param previous_offset [Integer] position in the stream
    # @param length [Integer] if given, the length of the vector
    # @param parent [Structure] if given, parent structure
    # @param index [Integer] index if part of a repeated field inside parent
    def self.size(value = nil, previous_offset: 0, length: nil, parent: nil, index: nil)
      if length || value.nil?
        shape(value, previous_offset: previous_offset, kind: DataRange, length: length, parent: parent, index: index).size
      else
        value.__shape(previous_offset: previous_offset, parent: parent, index: index, kind: DataRange).size
      end
    end

    # Return the structure class fields
    # @return [Array<Field>]
    def __fields
      return self.class.fields
    end

  end

end
