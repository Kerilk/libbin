require 'stringio'

module LibBin

  # Refinement to Range allowing  reducing ranges through the + operator
  module RangeRefinement
    refine Range do
      # Union of two ranges
      # @return [Range]
      def +(other)
        return other.dup unless min
        return self.dup unless other.min
        Range::new(min <= other.min ? min : other.min,
                   max >= other.max ? max : other.max)
      end
    end
  end

  # Classs that can be used to get the shape of a {Structure} or of a {Structure::Scalar}.
  class DataRange
    using RangeRefinement
    attr_reader :range

    # @overload initialize(min, max)
    #   Create a new shape starting and +min+ and ending at max.
    #   This shape has no members.
    #   @param min [Integer] start of the shape
    #   @param max [Integer] end of the shape
    #   @return [DataShape] a new DataShape
    # @overload initialize(members)
    #   Creates a new shape by reducing the shape of it's memebers.
    #   @param members [DataShape] the members composing the shape
    #   @return [DataShape] a new DataShape
    def initialize(*args)
      if args.length == 2
        @range = Range::new(args[0], args[1])
      else
        if args[0].kind_of?(Hash)
          @range = args[0].values.compact.collect(&:range).compact.reduce(:+)
        else
          @range = args[0].compact.collect(&:range).compact.reduce(:+)
        end
      end
    end

    # Return the beginning of the shape
    # @return [Integer, nil]
    def first
      @range&.first
    end

    # Return the end of the shape
    # @return [Integer, nil]
    def last
      @range&.last
    end

    # Return the size of the shape
    # @return [Integer]
    def size
      @range ? @range.size : 0
    end

    # Return whether this shape represents anonymous padding
    # @return [Boolean]
    def padding?
      false
    end

    # @!visibility private
    def __extend_range(min_off, max_off)
      extra = Range.new(min_off, max_off)
      @range = @range ? (@range + extra) : extra
      self
    end

  end

  # Default class used to get the shape of a {Structure} or of a {Structure::Scalar}.
  # It maintains a memory of it's members
  class DataShape # < DataRange
    using RangeRefinement
    attr_reader :members

    # Shape class used for anonymous padding directives (`skip`, `align_to`).
    class Padding < DataShape
      # @return [Boolean] true
      def padding?
        true
      end
    end

    # Add method readers for members
    def method_missing(m, *arg, &block)
      return @members[m] if @members && @members.key?(m)
      super
    end

    def respond_to_missing?(m, include_private = false)
      (@members && @members.key?(m)) || super
    end

    # Represents one leaf field span in a {DataShape}.
    Span = Struct.new(:path, :range, :padding, keyword_init: true) do
      # @return [Integer]
      def first
        range.first
      end

      # @return [Integer]
      def last
        range.last
      end

      # @return [Integer]
      def size
        range.size
      end

      # @return [Boolean]
      def padding?
        !!padding
      end
    end

    # Represents a byte range covered by two or more overlapping non-padding spans.
    Overlap = Struct.new(:range, :entries, keyword_init: true) do
      # @return [Integer]
      def first
        range.first
      end

      # @return [Integer]
      def last
        range.last
      end

      # @return [Integer]
      def size
        range.size
      end
    end

    # @overload initialize(min, max)
    #   Create a new shape starting and +min+ and ending at max.
    #   This shape has no members.
    #   @param min [Integer] start of the shape
    #   @param max [Integer] end of the shape
    #   @return [DataShape] a new DataShape
    # @overload initialize(members)
    #   Creates a new shape by reducing the shape of it's memeber.
    #   Members can be accessed through {members}.
    #   @param members [DataShape] the members composing the shape
    #   @return [DataShape] a new DataShape
    def initialize(*args)
      @members = nil
      if args.length == 1
        @members = args[0]
      end
      super
    end

    # Return flattened leaf spans from this shape hierarchy sorted by start/end offset.
    # @param include_padding [Boolean] whether to include {DataShape::Padding} spans
    # @param prefix [String, nil] optional path prefix
    # @return [Array<Span>]
    def leaves(include_padding: false, prefix: nil)
      out = []
      collect_leaves(self, prefix, include_padding, out)
      out.sort_by! { |s| [s.first, s.last, s.path] }
      out
    end

    # Return uncovered byte ranges within this shape's range (or +0...total_size+).
    # @param total_size [Integer, nil] optional total stream/buffer byte size
    # @param ignore_padding [Boolean] treat padding directives as gaps when true
    # @return [Array<Range>]
    def gaps(total_size: nil, ignore_padding: false)
      if total_size
        tot = Integer(total_size)
        return [] if tot <= 0
        win_start = 0
        win_end = tot - 1
        if @range && @range.size > 0 && @range.last > win_end
          win_end = @range.last
        end
      else
        return [] if @range.nil? || @range.size <= 0
        win_start = @range.first
        win_end = @range.last
      end

      spans = leaves(include_padding: !ignore_padding).select { |s| s.range && s.range.size > 0 }
      result = []
      cursor = win_start
      spans.each do |s|
        next if s.last < cursor
        break if s.first > win_end
        result << (cursor..(s.first - 1)) if s.first > cursor
        cursor = s.last + 1 if s.last + 1 > cursor
      end
      result << (cursor..win_end) if cursor <= win_end
      result
    end

    # Detect overlapping non-padding byte ranges.
    # @return [Array<Overlap>]
    def overlaps
      spans = leaves(include_padding: false).select { |s| s.range && s.range.size > 0 }
      return [] if spans.length < 2

      events = []
      spans.each do |s|
        events << [s.first, 1, s]
        events << [s.last + 1, -1, s]
      end
      events.sort_by! { |pos, kind, _| [pos, kind] }

      active = []
      result = []
      idx = 0
      n = events.length
      while idx < n
        pos = events[idx][0]
        while idx < n && events[idx][0] == pos
          _, kind, s = events[idx]
          if kind == 1
            active << s
          else
            pos_idx = active.index(s)
            active.delete_at(pos_idx) if pos_idx
          end
          idx += 1
        end
        if idx < n && active.length >= 2
          next_pos = events[idx][0]
          if next_pos > pos
            seg = pos..(next_pos - 1)
            entries = active.dup
            if !result.empty? && result.last.last + 1 == seg.first && result.last.entries == entries
              result[-1] = Overlap.new(range: (result.last.first..seg.last), entries: entries)
            else
              result << Overlap.new(range: seg, entries: entries)
            end
          end
        end
      end
      result
    end

    # Render an aligned offset/size/field layout table for reverse-engineering.
    # @param max_depth [Integer, nil] maximum nesting depth to expand
    # @param total_size [Integer, nil] optional total stream/buffer byte size for gap reporting
    # @param show_gaps [Boolean] include uncovered byte ranges as +<GAP>+ rows
    # @param show_overlaps [Boolean] annotate rows colliding with overlapping ranges
    # @param collapse_arrays [Boolean] collapse arrays into one summary row
    # @return [String]
    def to_table(max_depth: nil, total_size: nil, show_gaps: true, show_overlaps: true, collapse_arrays: false)
      rows = []
      collect_table_rows(self, nil, 0, max_depth, collapse_arrays, rows)

      gap_list = gaps(total_size: total_size, ignore_padding: false)
      ov_list = overlaps

      if show_gaps
        gap_list.each do |g|
          rows << { first: g.first, last: g.last, size: g.size, label: "<GAP>", pad: false, gap: true }
        end
      end

      rows.sort_by! { |r| [r[:first], r[:last], r[:gap] ? 1 : 0, r[:label]] }

      max_off = rows.map { |r| r[:last] }.max || 0
      max_off = [max_off, total_size - 1].max if total_size && total_size > 0
      hex_w = [max_off.to_s(16).length, 4].max

      formatted = rows.map do |r|
        start_s = format("0x%0#{hex_w}x", r[:first])
        end_s = format("0x%0#{hex_w}x", r[:last])
        size_s = r[:size].to_s
        notes = []
        notes << "<PAD>" if r[:pad]
        if show_overlaps && !r[:gap] && !r[:pad]
          hits = ov_list.select { |ov| ov.first <= r[:last] && ov.last >= r[:first] }
          notes << "[OVERLAP]" unless hits.empty?
        end
        [start_s, end_s, size_s, r[:label], notes.join(" ")]
      end

      w_start = ["Start".length, formatted.map { |c| c[0].length }.max || 0].max
      w_end   = ["End".length, formatted.map { |c| c[1].length }.max || 0].max
      w_size  = ["Size".length, formatted.map { |c| c[2].length }.max || 0].max
      w_label = ["Field".length, formatted.map { |c| c[3].length }.max || 0].max

      lines = []
      lines << format("%-#{w_start}s  %-#{w_end}s  %#{w_size}s  %-#{w_label}s  %s", "Start", "End", "Size", "Field", "Notes").rstrip
      lines << "#{'-' * w_start}  #{'-' * w_end}  #{'-' * w_size}  #{'-' * w_label}  -----"
      formatted.each do |c|
        lines << format("%-#{w_start}s  %-#{w_end}s  %#{w_size}s  %-#{w_label}s  %s", *c).rstrip
      end

      tot_span = total_size ? [total_size, (@range && @range.size > 0 ? @range.last + 1 : 0)].max : size
      gap_bytes = gap_list.sum(&:size)
      lines << format("Total: %d bytes | Gaps: %d (%d bytes) | Overlaps: %d", tot_span, gap_list.length, gap_bytes, ov_list.length)
      lines.join("\n")
    end

    private

    def collect_leaves(node, prefix, include_padding, out)
      return if node.nil?
      if node.is_a?(Array)
        node.each_with_index do |elem, i|
          next if elem.nil?
          collect_leaves(elem, "#{prefix}[#{i}]", include_padding, out)
        end
      elsif node.is_a?(Hash)
        node.each do |k, v|
          next if v.nil?
          if k.to_s.match?(/\A__anon_\d+\z/) && v.is_a?(DataShape) && v.members.is_a?(Hash)
            collect_leaves(v.members, prefix, include_padding, out)
          else
            sub_path = prefix ? "#{prefix}.#{k}" : k.to_s
            collect_leaves(v, sub_path, include_padding, out)
          end
        end
      elsif node.is_a?(DataRange)
        mem = node.respond_to?(:members) ? node.members : nil
        if mem.nil?
          return if prefix.nil? && !node.padding?
          r = node.range
          return if r.nil? || r.size <= 0
          return if node.padding? && !include_padding
          out << Span.new(path: prefix || "<pad>", range: r, padding: node.padding?)
        else
          collect_leaves(mem, prefix, include_padding, out)
        end
      end
    end

    def collect_table_rows(node, prefix, depth, max_depth, collapse_arrays, out)
      return if node.nil?
      if node.is_a?(Array)
        if collapse_arrays
          elems = node.compact.select { |e| e.range && e.range.size > 0 }
          return if elems.empty?
          r = elems.map(&:range).reduce(:+)
          out << { first: r.first, last: r.last, size: r.size, label: "#{prefix}[0..#{elems.length - 1}] (#{elems.length}x)", pad: false, gap: false }
        else
          node.each_with_index do |elem, i|
            next if elem.nil?
            collect_table_rows(elem, "#{prefix}[#{i}]", depth + 1, max_depth, collapse_arrays, out)
          end
        end
      elsif node.is_a?(Hash)
        node.each do |k, v|
          next if v.nil?
          if k.to_s.match?(/\A__anon_\d+\z/) && v.is_a?(DataShape) && v.members.is_a?(Hash)
            collect_table_rows(v.members, prefix, depth, max_depth, collapse_arrays, out)
          else
            sub_path = prefix ? "#{prefix}.#{k}" : k.to_s
            collect_table_rows(v, sub_path, depth + 1, max_depth, collapse_arrays, out)
          end
        end
      elsif node.is_a?(DataRange)
        mem = node.respond_to?(:members) ? node.members : nil
        if mem.nil?
          return if prefix.nil? && !node.padding?
          r = node.range
          return if r.nil? || r.size <= 0
          label = node.padding? ? (prefix || "<PAD>") : prefix
          out << { first: r.first, last: r.last, size: r.size, label: label, pad: node.padding?, gap: false }
        elsif mem.is_a?(Array) && collapse_arrays
          elems = mem.compact.select { |e| e.range && e.range.size > 0 }
          return if elems.empty?
          r = elems.map(&:range).reduce(:+)
          out << { first: r.first, last: r.last, size: r.size, label: "#{prefix}[0..#{elems.length - 1}] (#{elems.length}x)", pad: false, gap: false }
        elsif max_depth && depth >= max_depth
          r = node.range
          return if r.nil? || r.size <= 0
          out << { first: r.first, last: r.last, size: r.size, label: prefix || "<root>", pad: node.padding?, gap: false }
        else
          collect_table_rows(mem, prefix, depth, max_depth, collapse_arrays, out)
        end
      end
    end

  end

  # @abstract This class is used to describe a binary data structure
  # composed of different fields.
  class Structure

    # @!parse
    #   # Field class that is instantiated to describe a structure field.
    #   # Instances are immutable.
    #   class Field
    #     attr_reader :name
    #     attr_reader :type
    #     attr_reader :length
    #     attr_reader :count
    #     attr_reader :offset
    #     attr_reader :condition
    #     attr_reader :align
    #     attr_reader :expect
    #
    #     # @method relative_offset?
    #     # Returns +true+ if the field offset should be relative to its parent.
    #     # @return [Boolean] field offset is relative
    #
    #     # @method sequence?
    #     # Returns +true+ if the field is a sequence
    #     # @return [Boolean] field is a sequence
    #   end

    # Define a new field in the structure
    # @param name [Symbol, String] the name of the field.
    # @param type [Class, String, Proc] the type of the field, as a Class, or
    #   as a String or Proc that will be evaluated in the context of the
    #   {Structure} instance.
    # @param length [Integer, String, Proc] if given, consider the field a
    #   vector of the type. The length is either a constant Integer of a
    #   String or Proc that will be evaluated in the context of the
    #   {Structure} instance.
    # @param count [Integer, String, Proc] if given, consider the field is
    #   repeated count times. The count is either a constant Integer of a
    #   String or Proc that will be evaluated in the context of the
    #   {Structure} instance.
    # @param offset [integer, String, Proc] if given, the absolute offset in
    #   the file, or the offset from the parent position, where the field can
    #   be found. See relative offset. The offset is either a constant
    #   Integer of a String or Proc that will be evaluated in the context
    #   of the {Structure} instance.
    # @param sequence [Boolean] if true, +type+, +length+, +offset+, and
    #   +condition+ are evaluated for each repetition.
    # @param condition [String, Proc] if given, the field, or repetition of the
    #   field can be conditionally present. The condition will be evaluated in
    #   the context of the {Structure} instance.
    # @param relative_offset [Boolean] consider the +offset+ relative to the
    #   field +parent+.
    # @param align [Boolean,Integer] if given, align the field. If given as an
    #   Integer it must be a power of 2. Else the field is aligned to the
    #   field's type preferred alignment.
    # @param expect [Proc, Object] if given, the field value must validate or
    #   an eexception is raised. If a proc the proc resulted must be truthy. If
    #   not, the object will be tested for equality.
    # @return self
    def self.resolve_align(type, align)
      if type.respond_to?(:always_align) && type.always_align
        al = type.align
        if align.kind_of?(Integer)
          align = align >= al ? align : al
        else
          align = al
        end
      end
      if align == true
        # Automatic alignment not supported for dynamic types
        if type.respond_to?(:align)
          align = type.align
        else
          raise LibBin::AlignmentError, "alignment is unsupported for dynamic types"
        end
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
        else
          unless seen[fname]
            seen[fname] = true
            list << fname
          end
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

    __set_data_types_file(__FILE__)

    def self.field(name, type = FIELD_TYPE_UNSET, length: nil, count: nil, offset: nil,
                   sequence: false, condition: nil, relative_offset: false,
                   align: false, expect: nil, null_offset: 0)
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
                                               null_offset)])
        attr_accessor hidden
        promote_embedded_accessors(hidden, type)
        return self
      end

      align = resolve_align(type, align)
      set_fields_array(@fields + [Field::new(name, type, length, count, offset, sequence,
                                             condition, relative_offset, align, expect,
                                             null_offset)])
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
    #       # @method shape(value = nil, offset = 0, parent = nil, index = nil, kind = DataShape, length = nil)
    #       #   @scope class
    #       #   Returns the shape of a field of type {$1}
    #       #   @param value [Object] ignored.
    #       #   @param offset [Integer] start of the shape.
    #       #   @param parent [Structure] ignored.
    #       #   @param index [Integer] ignored.
    #       #   @param kind [Class] shape class. Will be instantiated through
    #       #     new with the +offset+ and <tt>offset + sizeof($3) * length - 1</tt>.
    #       #   @param length [Integer] if given the length of the vector. Else
    #       #     the length is considered to be 1.
    #       #   @return [kind] a new instance of +kind+
    #       # @method size(value = nil, offset = 0, parent = nil, index = nil, length = nil)
    #       #   @scope class
    #       #   Returns the size of a field of type {$1}.
    #       #   @param value [Object] ignored.
    #       #   @param offset [Integer] ignored.
    #       #   @param parent [Structure] ignored.
    #       #   @param index [Integer] ignored.
    #       #   @param length [Integer] if given the length of the vector. Else
    #       #     the length is considered to be 1.
    #       #   @return [Integer] the type <tt>sizeof($3) * length</tt>.
    #       # @method load(input, input_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
    #       #   @scope class
    #       #   Load a field of type {$1} from +input+, and return it.
    #       #   @param input [IO] the stream to load the field from.
    #       #   @param input_big [Boolean] the endianness of +input+
    #       #   @param parent [Structure] ignored.
    #       #   @param index [Integer] ignored.
    #       #   @param length [Integer] if given the length of the vector. Else
    #       #     the length is considered to be 1.
    #       #   @return [Numeric, Array<Numeric>] the Ruby representation of the
    #       #     type, or the Array representation of the vector if +length+
    #       #     was specified
    #       # @method dump(value, output, output_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
    #       #   @scope class
    #       #   Dump a field of class {$1} to +output+.
    #       #   @param value [Numeric, Array<Numeric>] the Ruby representation
    #       #     of the type, or the Array representation of the vector if
    #       #     +length+ is specified.
    #       #   @param output [IO] the stream to dump the field to.
    #       #   @param output_big [Boolean] the endianness of +output+.
    #       #   @param parent [Structure] ignored.
    #       #   @param index [Integer] ignored.
    #       #   @param length [Integer] if given the length of the vector. Else
    #       #     the length is considered to be 1.
    #       #   @return [nil]
    #       # @method convert(input, output, input_big = LibBin::default_big?, output_big = !input_big, parent = nil, index = nil, length = nil)
    #       #   @scope class
    #       #   Convert a field of class {$1} by loading it from +input+ and
    #       #   dumping it to +output+. Returns the loaded field.
    #       #   @param input [IO] the stream to load the field from.
    #       #   @param output [IO] the stream to dump the field to.
    #       #   @param input_big [Boolean] the endianness of +input+
    #       #   @param output_big [Boolean] the endianness of +output+.
    #       #   @param parent [Structure] ignored.
    #       #   @param index [Integer] ignored.
    #       #   @param length [Integer] if given the length of the vector. Else
    #       #     the length is considered to be 1.
    #       #   @return [Numeric, Array<Numeric>] the Ruby representation of the
    #       #     type, or the Array representation of the vector if +length+
    #       #     was specified
    #     end
    #   @!method $2 method_signature(name, length: nil, count: nil, offset: nil, sequence: false, condition: nil, relative_offset: false, align: false)
    #     @!scope class
    #     Create a new field of type {$1} and name +name+. See {field} for options.
    #     @return self
    #
    def self.define_scalar_constructor(klassname, name, mapped_type, description)
      klass = const_get(klassname)
      define_singleton_method(name) do |field_name, length: nil, count: nil, offset: nil, sequence: false, condition: nil, relative_offset: false, align: false, expect: nil, null_offset: 0|
        self.field(field_name, klass, length: length, count: count, offset: offset,
                   sequence: sequence, condition: condition,
                   relative_offset: relative_offset, align: align,
                   expect: expect, null_offset: null_offset)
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

    # @!parse
    #   # A string type, can be NULL terminated or have an arbitrary length.
    #   class Str < Scalar
    #   end

    # Create a new field of type {Str} (or {ZStr} if +trim: true+) and name +name+. See {field} for options.
    # @return self
    def self.string(field_name, length = nil, count: nil, offset: nil, sequence: false, condition: nil, relative_offset: false, align: false, expect: nil, null_offset: 0, trim: false)
      klass = trim ? ZStr : Str
      self.field(field_name, klass, length: length, count: count, offset: offset,
                 sequence: sequence, condition: condition,
                 relative_offset: relative_offset, align: align,
                 expect: expect, null_offset: null_offset)
    end

    # Create a new field of type {ZStr} (NUL-terminated or NUL-trimmed string) and name +name+. See {field} for options.
    # @return self
    def self.zstring(field_name, length = nil, count: nil, offset: nil, sequence: false, condition: nil, relative_offset: false, align: false, expect: nil, null_offset: 0)
      self.field(field_name, ZStr, length: length, count: count, offset: offset,
                 sequence: sequence, condition: condition,
                 relative_offset: relative_offset, align: align,
                 expect: expect, null_offset: null_offset)
    end

    @skip_fill_classes = {}
    @align_fill_classes = {}

    def self.skip_class_for_fill(fill)
      raise ArgumentError, "fill must be an Integer in 0..255: #{fill.inspect}" unless fill.is_a?(Integer) && fill >= 0 && fill <= 255
      return Skip if fill == 0
      @skip_fill_classes[fill] ||= Class.new(Skip) do |c|
        c.instance_variable_set(:@fill, fill)
      end
    end
    private_class_method :skip_class_for_fill

    def self.align_class_for_fill(fill)
      raise ArgumentError, "fill must be an Integer in 0..255: #{fill.inspect}" unless fill.is_a?(Integer) && fill >= 0 && fill <= 255
      return AlignTo if fill == 0
      @align_fill_classes[fill] ||= Class.new(AlignTo) do |c|
        c.instance_variable_set(:@fill, fill)
      end
    end
    private_class_method :align_class_for_fill

    # Skip +length+ bytes without declaring a named field.
    # @param length [Integer, String, Proc] number of bytes to skip / zero-fill
    # @param fill [Integer] fill byte used on dump (0..255)
    # @return self
    def self.skip(length, fill: 0, count: nil, offset: nil, sequence: false, condition: nil, relative_offset: false, align: false, null_offset: 0)
      klass = Structure.send(:skip_class_for_fill, fill)
      self.field(nil, klass, length: length, count: count, offset: offset,
                 sequence: sequence, condition: condition,
                 relative_offset: relative_offset, align: align,
                 null_offset: null_offset)
    end

    # Pad or skip to the next +alignment+ byte boundary (power of 2).
    # @param alignment [Integer] byte boundary (must be a positive power of 2)
    # @param fill [Integer] fill byte used on dump (0..255)
    # @return self
    def self.align_to(alignment, fill: 0, condition: nil)
      unless alignment.kind_of?(Integer) && alignment > 0 && (alignment - 1) & alignment == 0
        raise LibBin::AlignmentError, "alignment must be a power of 2"
      end
      klass = Structure.send(:align_class_for_fill, fill)
      self.field(nil, klass, length: alignment, condition: condition)
    end

    class << self
      alias pad_to align_to
    end

    # Base class for UTF-16 encoded strings (fixed code-unit length or NUL-terminated).
    class UTF16Base
      class << self
        def fixed_big
          nil
        end

        def trim?
          true
        end

        def always_align
          false
        end

        def align
          2
        end

        def size(value = nil, previous_offset = 0, parent = nil, index = nil, length = nil)
          if length
            len = Integer(length)
            raise ArgumentError, "length must be non-negative: #{len}" if len < 0
            return 2 * len
          end
          raise TypeError, "no implicit conversion of #{value.class} into String" unless value.is_a?(String)
          value.encode(Encoding::UTF_16LE).bytesize + 2
        end

        def shape(value = nil, previous_offset = 0, parent = nil, index = nil, kind = DataShape, length = nil)
          previous_offset ||= 0
          kind ||= DataShape
          if length
            len = Integer(length)
            raise ArgumentError, "length must be non-negative: #{len}" if len < 0
            return kind.new(previous_offset, previous_offset - 1 + 2 * len)
          end
          raise TypeError, "no implicit conversion of #{value.class} into String" unless value.is_a?(String)
          bytes = value.encode(Encoding::UTF_16LE).bytesize + 2
          kind.new(previous_offset, previous_offset - 1 + bytes)
        end

        def load(input, input_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
          ibig = resolve_big(input_big)
          raw, _terminated = read_raw(input, ibig, parent, length)
          decode_raw(raw, ibig, !length.nil?)
        end

        def dump(value, output, output_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
          raise TypeError, "no implicit conversion of #{value.class} into String" unless value.is_a?(String)
          obig = resolve_big(output_big)
          encoded = value.encode(encoding_for(obig)).b
          if length
            len = Integer(length)
            raise ArgumentError, "length must be non-negative: #{len}" if len < 0
            Str.dump(encoded, output, obig, parent, nil, 2 * len)
          else
            Str.dump(encoded + "\x00\x00".b, output, obig, parent)
          end
          nil
        end

        def convert(input, output, input_big = LibBin::default_big?, output_big = !input_big, parent = nil, index = nil, length = nil)
          ibig = resolve_big(input_big)
          obig = fixed_big.nil? ? (output_big.nil? ? !ibig : !!output_big) : fixed_big
          raw, terminated = read_raw(input, ibig, parent, length)
          out_bytes = ibig == obig ? raw : swap_utf16_bytes(raw)
          if length
            Str.dump(out_bytes, output, obig, parent, nil, out_bytes.bytesize)
          else
            out_bytes = out_bytes + "\x00\x00".b if terminated
            Str.dump(out_bytes, output, obig, parent)
          end
          decode_raw(raw, ibig, !length.nil?)
        end

        private

        def resolve_big(flag)
          return fixed_big unless fixed_big.nil?
          flag.nil? ? LibBin::default_big? : !!flag
        end

        def encoding_for(big)
          big ? Encoding::UTF_16BE : Encoding::UTF_16LE
        end

        def read_raw(input, big, parent, length)
          if length
            len = Integer(length)
            raise ArgumentError, "length must be non-negative: #{len}" if len < 0
            return ["".b, false] if len == 0
            return [Str.load(input, big, parent, nil, 2 * len), false]
          end
          buf = "".b
          terminated = false
          loop do
            begin
              chunk = Str.load(input, big, parent, nil, 2)
            rescue RuntimeError => e
              raise unless e.message.start_with?("could not read enough data:")
              if e.message.start_with?("could not read enough data: got 0")
                raise EOFError, "end of file reached" if buf.empty?
                break
              end
              raise
            end
            if chunk == "\x00\x00".b
              terminated = true
              break
            end
            buf << chunk
          end
          [buf, terminated]
        end

        def decode_raw(raw, big, fixed_len)
          slice = raw
          if fixed_len && trim?
            i = 0
            n = raw.bytesize
            while i + 1 < n
              if raw.getbyte(i) == 0 && raw.getbyte(i + 1) == 0
                slice = raw.byteslice(0, i)
                break
              end
              i += 2
            end
          end
          slice.dup.force_encoding(encoding_for(big)).encode(Encoding::UTF_8)
        end

        def swap_utf16_bytes(raw)
          raw.unpack("n*").pack("v*")
        end
      end
    end

    class UTF16 < UTF16Base; end
    class UTF16Raw < UTF16Base; def self.trim?; false; end; end
    class UTF16_LE < UTF16Base; def self.fixed_big; false; end; end
    class UTF16_LERaw < UTF16_LE; def self.trim?; false; end; end
    class UTF16_BE < UTF16Base; def self.fixed_big; true; end; end
    class UTF16_BERaw < UTF16_BE; def self.trim?; false; end; end

    # Create a UTF-16 string field following stream endianness.
    # @return self
    def self.utf16(field_name, length = nil, count: nil, offset: nil, sequence: false, condition: nil, relative_offset: false, align: false, expect: nil, null_offset: 0, trim: true)
      klass = trim ? UTF16 : UTF16Raw
      self.field(field_name, klass, length: length, count: count, offset: offset,
                 sequence: sequence, condition: condition,
                 relative_offset: relative_offset, align: align,
                 expect: expect, null_offset: null_offset)
    end

    # Create a little-endian UTF-16 string field.
    # @return self
    def self.utf16_le(field_name, length = nil, count: nil, offset: nil, sequence: false, condition: nil, relative_offset: false, align: false, expect: nil, null_offset: 0, trim: true)
      klass = trim ? UTF16_LE : UTF16_LERaw
      self.field(field_name, klass, length: length, count: count, offset: offset,
                 sequence: sequence, condition: condition,
                 relative_offset: relative_offset, align: align,
                 expect: expect, null_offset: null_offset)
    end

    # Create a big-endian UTF-16 string field.
    # @return self
    def self.utf16_be(field_name, length = nil, count: nil, offset: nil, sequence: false, condition: nil, relative_offset: false, align: false, expect: nil, null_offset: 0, trim: true)
      klass = trim ? UTF16_BE : UTF16_BERaw
      self.field(field_name, klass, length: length, count: count, offset: offset,
                 sequence: sequence, condition: condition,
                 relative_offset: relative_offset, align: align,
                 expect: expect, null_offset: null_offset)
    end

    # @abstract A parent class representing an enumeration that is loading integers as symbols.
    # Useer should inherit this base class.
    class Enum
      class << self
        #get the enum map
        attr_reader :map
        # Signedness of the underlying type
        attr_reader :signed
        # Get the underlying type
        attr_accessor :type

        # Specify the size of the underlying type
        def set_type_size(sz, signed = true, big = nil)
          tname = "#{signed ? "" : "U"}Int#{sz}"
          tname << (big ? "_BE" : "_LE") unless big.nil?
          begin
            t = Structure.const_get(tname)
          rescue NameError
            raise "unsupported enum type #{tname}"
          end
          @type = t
          @signed = signed
          return sz
        end

        # Get the underlying type size in bytes
        def type_size
          @type.size
        end

        # Set the enum map
        # @param m [Hash{Symbol=>Integer}] enum values
        def map=(m)
          @map_to = m.invert
          @map_from = @map = m
        end
        alias set_map map=

        # @!visibility private
        def inherited(subclass)
          subclass.instance_variable_set(:@type, Int32)
          subclass.instance_variable_set(:@signed, true)
        end
      end

      # Returns the underlying type +always_align+ property
      def self.always_align
        @type.always_align
      end

      # Returns the underlying type +align+ property
      def self.align
        @type.align
      end

      # Forwards the call to the underlying type
      def self.size(value = nil, previous_offset = 0, parent = nil, index = nil, length = nil)
        @type.size(value, previous_offset, parent, index, length)
      end

      # Forwards the call to the underlying type
      def self.shape(value = nil, previous_offset = 0, parent = nil, index = nil, kind = DataShape, length = nil)
        @type.shape(value, previous_offset, parent, index, kind, length)
      end

      # Load a field of type {Enum} from +input+, and return it.
      # @param input [IO] the stream to load the field from.
      # @param input_big [Boolean] the endianness of +input+
      # @param parent [Structure] ignored.
      # @param index [Integer] ignored.
      # @param length [Integer] if given the length of the vector. Else
      #   the length is considered to be 1.
      # @return [Symbol,Integer,Array<Symbol,Integer>] the Ruby
      #   representation of the type, or the Array representation of the
      #   vector if +length+ was specified
      def self.load(input, input_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
        v = @type.load(input, input_big, parent, index, length)
        if length
          v.collect { |val|
             n = @map_to[val]
             n = val unless n
             n
          }
        else
          n = @map_to[v]
          n = v unless n
          n
        end
      end

      # Convert a field of class {Enum} by loading it from +input+ and
      # dumping it to +output+. Returns the loaded field.
      # @param input [IO] the stream to load the field from.
      # @param output [IO] the stream to dump the field to.
      # @param input_big [Boolean] the endianness of +input+
      # @param output_big [Boolean] the endianness of +output+.
      # @param parent [Structure] ignored.
      # @param index [Integer] ignored.
      # @param length [Integer] if given the length of the vector. Else
      #   the length is considered to be 1.
      # @return [Symbol,Integer,Array<Symbol,Integer>] the Ruby representation
      #   of the type, or the Array representation of the vector if +length+
      #   was specified
      def self.convert(input, output, input_big = LibBin::default_big?, output_big = !input_big, parent = nil, index = nil, length = nil)
        v = @type.convert(input, output, input_big, output_big, parent, index, length)
        if length
          v.collect { |val|
             n = @map_to[val]
             n = val unless n
             n
          }
        else
          n = @map_to[v]
          n = v unless n
          n
        end
      end

      # Dump a field of class {Enum} to +output+.
      # @param value [Numeric, Array<Numeric>] the Ruby representation
      #   of the type, or the Array representation of the vector if
      #   +length+ is specified.
      # @param output [IO] the stream to dump the field to.
      # @param output_big [Boolean] the endianness of +output+.
      # @param parent [Structure] ignored.
      # @param index [Integer] ignored.
      # @param length [Integer] if given the length of the vector. Else
      #   the length is considered to be 1.
      # @return [nil]
      def self.dump(value, output, output_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
        if length
          v = length.times.collect { |i|
            val = @map_from[value[i]]
            val = value[i] unless val
            val
          }
        else
          v = @map_from[value]
          v = value unless v
        end
        @type.dump(v, output, output_big, parent, index, length)
      end
    end

    # Create a new field of a type inheriting from {Enum} and name +name+.
    # See {field} for more options
    # @param name [Symbol,String] name of the field.
    # @param map [Hash{Symbol => Integer}] enum values.
    # @param size [Integer] size in bits of the underlying integer
    # @param signed [Boolean] signedness of the underlying type
    # @param big [Boolean] endianness of the underlying type
    # @return self
    def self.enum(name, map, size: 32, signed: false, big: nil, length: nil, count: nil, offset: nil, sequence: false, condition: nil, relative_offset: false, align: false, expect: nil, null_offset: 0)
      klass = Class.new(Enum) do |c|
        c.set_type_size(size, signed, big)
        c.set_map(map)
      end
      self.field(name, klass, length: length, count: count, offset: offset,
                 sequence: sequence, condition: condition,
                 relative_offset: relative_offset, align: align,
                 expect: expect, null_offset: null_offset)
    end

    # @abstract A parent class that represent a bitfield that is
    # loading integers as an instance of itself.
    # User should inherit this base class.
    class Bitfield
      class << self
        # Bitfield's field names and number of bits
        attr_reader :map
        # Signedness of the underlying type
        attr_reader :signed
        # Underlying type
        attr_reader :type
        # Bit packing order (:lsb or :msb)
        attr_reader :bit_order

        # Set the bit packing order (:lsb or :msb)
        def bit_order=(order)
          unless order == :lsb || order == :msb
            raise ArgumentError, "bit_order must be :lsb or :msb (got #{order.inspect})"
          end
          if order == :msb && defined?(@map) && @map
            num_bits = @type.size * 8
            used = @map.values.collect { |bits, *| bits }.select { |bits| bits > 0 }.sum
            if used > num_bits
              raise ArgumentError, "bitfield map (#{used} bits) exceeds #{@type} (#{num_bits} bits)"
            end
          end
          @bit_order = order
        end
        alias set_bit_order bit_order=

        # Set the size and signedness of the underlying type
        def set_type_size(sz, signed = false, big = nil)
          tname = "#{signed ? "" : "U"}Int#{sz}"
          tname << (big ? "_BE" : "_LE") unless big.nil?
          begin
            t = Structure.const_get(tname)
          rescue NameError
            raise "unsupported bitfield type #{tname}"
          end
          @type = t
          @signed = signed
          return sz
        end

        # Set the underlying type
        def type=(type)
          @type = type
          @signed = type.name.split('::').last[0] != "U"
          type
        end
        alias set_type type=

        # Set the bitfield's field names and bit specs
        # Creates accessor to fields for instance of this class
        def map=(m)
          raise "map already set" if defined?(@map) && @map
          parsed = {}
          used = 0
          m.each do |k, spec|
            case spec
            when Integer
              bits = spec
              field_signed = nil
              is_bool = false
            when :bool
              bits = 1
              field_signed = false
              is_bool = true
            when Hash
              is_bool = !!(spec[:bool] || spec[:type] == :bool)
              if spec.key?(:bits)
                bits = spec[:bits]
              elsif is_bool
                bits = 1
              else
                raise ArgumentError, "bitfield entry #{k.inspect} missing :bits"
              end
              raise ArgumentError, "boolean bitfield entry #{k.inspect} must be 1 bit" if is_bool && bits != 1
              field_signed = spec.key?(:signed) ? !!spec[:signed] : (is_bool ? false : nil)
            else
              raise ArgumentError, "unsupported bitfield spec for #{k.inspect}: #{spec.inspect}"
            end
            raise ArgumentError, "bit count must be a non-negative Integer: #{bits.inspect}" unless bits.is_a?(Integer) && bits >= 0
            used += bits if bits > 0
            parsed[k] = [bits, k.to_sym, :"#{k}=", field_signed, is_bool]
          end
          if (defined?(@bit_order) && @bit_order == :msb)
            num_bits = @type.size * 8
            if used > num_bits
              raise ArgumentError, "bitfield map (#{used} bits) exceeds #{@type} (#{num_bits} bits)"
            end
          end
          @map = parsed
          parsed.each do |k, (_, _, _, _, is_bool)|
            attr_accessor k
            alias_method :"#{k}?", k if is_bool
          end
          m
        end
        alias set_map map=

        # @!visibility private
        def inherited(subclass)
          subclass.instance_variable_set(:@type, (defined?(@type) && @type) ? @type : UInt32)
          subclass.instance_variable_set(:@signed, defined?(@signed) ? @signed : false)
          subclass.instance_variable_set(:@bit_order, (defined?(@bit_order) && @bit_order) ? @bit_order : :lsb)
        end
      end

      # Unused bits of underlying value
      attr_reader :__remainder

      # set only the unused bits of the underlying value
      def __remainder=(v) # only keep relevant bits of the remainder
        if v != 0
          num_bits = self.class.type.size * 8
          num_used_bits = self.class.map.values.collect { |bits, *| bits }.select { |bits| bits > 0 }.sum
          if num_used_bits < num_bits
            if self.class.bit_order == :msb
              v &= ((1 << (num_bits - num_used_bits)) - 1)
            else
              v &= (((1 << (num_bits - num_used_bits)) - 1) << num_used_bits)
            end
          else
            v = 0
          end
        end
        @__remainder = v
      end

      # @!visibility private
      def initialize
        @__remainder = 0
      end

      # @!visibility private
      def __set_value(val)
        num_bits = self.class.type.size * 8
        uval = val & ((1 << num_bits) - 1)
        default_signed = self.class.signed
        if self.class.bit_order == :msb
          shift_top = num_bits
          self.class.map.each { |_, (bits, _, s, field_signed, is_bool)|
            next if bits <= 0
            shift_top -= bits
            tmp = (uval >> shift_top) & ((1 << bits) - 1)
            uval ^= tmp << shift_top
            if is_bool
              send(s, tmp != 0)
            else
              use_signed = field_signed.nil? ? default_signed : field_signed
              tmp -= (1 << bits) if use_signed && tmp >= (1 << (bits - 1))
              send(s, tmp)
            end
          }
        else
          base = 0
          self.class.map.each { |_, (bits, _, s, field_signed, is_bool)|
            next if bits <= 0
            tmp = (uval >> base) & ((1 << bits) - 1)
            uval ^= tmp << base # remove bits from uval
            if is_bool
              send(s, tmp != 0)
            else
              use_signed = field_signed.nil? ? default_signed : field_signed
              tmp -= (1 << bits) if use_signed && tmp >= (1 << (bits - 1))
              send(s, tmp)
            end
            base += bits
          }
        end
        @__remainder = uval
      end

      # @!visibility private
      def __get_value
        num_bits = self.class.type.size * 8
        val = 0
        if self.class.bit_order == :msb
          shift_top = num_bits
          self.class.map.each { |_, (bits, g, _, _, is_bool)|
            next if bits <= 0
            shift_top -= bits
            raw = send(g)
            vbits = is_bool ? ((raw && raw != 0) ? 1 : 0) : (raw & ((1 << bits) - 1))
            val |= (vbits << shift_top)
          }
        else
          base = 0
          self.class.map.each { |_, (bits, g, _, _, is_bool)|
            next if bits <= 0
            raw = send(g)
            vbits = is_bool ? ((raw && raw != 0) ? 1 : 0) : (raw & ((1 << bits) - 1))
            val |= (vbits << base)
            base += bits
          }
        end
        val |= @__remainder
        if self.class.signed
          val -= (1 << num_bits) if val >= (1 << (num_bits - 1))
        end
        val
      end

      # Returns the underlying type +always_align+ property
      def self.always_align
        @type.always_align
      end

      # Returns the underlying type +align+ property
      def self.align
        @type.align
      end

      # Forwards the call to the underlying type
      def self.size(value = nil, previous_offset = 0, parent = nil, index = nil, length = nil)
        @type.size(value, previous_offset, parent, index, length)
      end

      # Forwards the call to the underlying type
      def self.shape(value = nil, previous_offset = 0, parent = nil, index = nil, kind = DataShape, length = nil)
        @type.shape(value, previous_offset, parent, index, kind, length)
      end

      # Load a {Bitfield} from +input+, and return it.
      # @param input [IO] the stream to load the field from.
      # @param input_big [Boolean] the endianness of +input+
      # @param parent [Structure] ignored.
      # @param index [Integer] ignored.
      # @param length [Integer] if given the length of the vector. Else
      #   the length is considered to be 1.
      # @return [Bitfield,Array<Bitfield>] an instance of self, or an
      #   Array if length was specified
      def self.load(input, input_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
        v = @type.load(input, input_big, parent, index, length)
        if length
          v.collect { |val|
             bf = self.new
             bf.__set_value(val)
             bf
          }
        else
          bf = self.new
          bf.__set_value(v)
          bf
        end
      end

      # Convert a {Bitfield} by loading it from +input+ and
      # dumping it to +output+. Returns the loaded field.
      # @param input [IO] the stream to load the field from.
      # @param output [IO] the stream to dump the field to.
      # @param input_big [Boolean] the endianness of +input+
      # @param output_big [Boolean] the endianness of +output+.
      # @param parent [Structure] ignored.
      # @param index [Integer] ignored.
      # @param length [Integer] if given the length of the vector. Else
      #   the length is considered to be 1.
      # @return [Bitfield,Array<Bitfield>] an instance of self, or an
      #   Array if length was specified
      def self.convert(input, output, input_big = LibBin::default_big?, output_big = !input_big, parent = nil, index = nil, length = nil)
        v = @type.convert(input, output, input_big, output_big, parent, index, length)
        if length
          v.collect { |val|
             bf = self.new
             bf.__set_value(val)
             bf
          }
        else
          bf = self.new
          bf.__set_value(v)
          bf
        end
      end

      # Dump a {Bitfield} to +output+.
      # @param value [Bitfield, Array<Bitfield>] the Ruby representation
      #   of the type, or the Array representation of the vector if
      #   +length+ is specified.
      # @param output [IO] the stream to dump the field to.
      # @param output_big [Boolean] the endianness of +output+.
      # @param parent [Structure] ignored.
      # @param index [Integer] ignored.
      # @param length [Integer] if given the length of the vector. Else
      #   the length is considered to be 1.
      # @return [nil]
      def self.dump(value, output, output_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
        v =
          if length
            length.times.collect { |i|
              value[i].__get_value
            }
          else
            value.__get_value
          end
        @type.dump(v, output, output_big, parent, index, length)
      end
    end

    CHOICE_UNSET = Object.new.freeze
    private_constant :CHOICE_UNSET

    # Shorthand symbol mapping for built-in types used by {#choice} and {#resolve_type}.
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
    def self.choice(name, tag, cases, default: CHOICE_UNSET, length: nil, count: nil, offset: nil,
                    sequence: false, condition: nil, relative_offset: false, align: false,
                    expect: nil, null_offset: 0)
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
        else
          found = match_cases.find { |matcher, _| matcher === tv }
          if found
            found[1]
          elsif !resolved_default.equal?(CHOICE_UNSET)
            resolved_default
          else
            raise LibBin::Error, "no matching choice case for #{name}: #{tv.inspect}"
          end
        end
      end

      all_types = (exact_cases.values + match_cases.map(&:last))
      all_types << resolved_default unless resolved_default.equal?(CHOICE_UNSET)
      has_nil_branch = all_types.any?(&:nil?)

      resolved_align =
        if align == true
          non_nil = all_types.compact
          raise LibBin::AlignmentError, "alignment is unsupported for dynamic types" if non_nil.empty? || !non_nil.all? { |t| t.respond_to?(:align) }
          m = non_nil.map(&:align).max || 0
          m > 0 ? m : false
        else
          align
        end

      combined_condition =
        if has_nil_branch
          user_cond = condition.is_a?(String) ? __preprocess_expression(condition) : condition
          proc do
            ok =
              if user_cond.nil?
                true
              elsif user_cond.is_a?(Proc)
                instance_exec(&user_cond)
              else
                user_cond
              end
            ok && !resolver.call(self).nil?
          end
        else
          condition
        end

      type_proc = proc { resolver.call(self) }
      self.field(name, type_proc, length: length, count: count, offset: offset,
                 sequence: sequence, condition: combined_condition,
                 relative_offset: relative_offset, align: resolved_align,
                 expect: expect, null_offset: null_offset)
    end

    # Define an inline sub-structure field (when +name_or_klass+ is a Symbol/String),
    # or an anonymous embedded structure (when +name_or_klass+ is +nil+ or a {Structure} class).
    # @return self
    def self.struct(name_or_klass = nil, length: nil, count: nil, offset: nil, sequence: false, condition: nil,
                    relative_offset: false, align: false, expect: nil, null_offset: 0, &block)
      if block
        name = name_or_klass
        klass = Class.new(LibBin::Structure, &block)
      elsif name_or_klass.is_a?(Class) && name_or_klass < LibBin::Structure
        name = nil
        klass = name_or_klass
      else
        raise ArgumentError, "struct requires a block or a LibBin::Structure subclass"
      end
      self.field(name, klass, length: length, count: count, offset: offset,
                 sequence: sequence, condition: condition,
                 relative_offset: relative_offset, align: align,
                 expect: expect, null_offset: null_offset)
    end

    # Define a union field (when +name_or_klass+ is a Symbol/String),
    # or an anonymous embedded union (when +name_or_klass+ is +nil+ or a {Union} class).
    # @return self
    def self.union(name_or_klass = nil, length: nil, count: nil, offset: nil, sequence: false, condition: nil,
                   relative_offset: false, align: false, expect: nil, null_offset: 0, &block)
      if block
        name = name_or_klass
        klass = Class.new(LibBin::Union, &block)
      elsif name_or_klass.is_a?(Class) && name_or_klass <= LibBin::Union
        name = nil
        klass = name_or_klass
      else
        raise ArgumentError, "union requires a block or a LibBin::Union subclass"
      end
      self.field(name, klass, length: length, count: count, offset: offset,
                 sequence: sequence, condition: condition,
                 relative_offset: relative_offset, align: align,
                 expect: expect, null_offset: null_offset)
    end

    # Create a new field of a type inheriting from {Bitfield} and name +name+.
    # See {field} for more options
    # @param name [Symbol,String] name of the field.
    # @param map [Hash{Symbol => Integer}] bitfield field names and number of bits.
    # @param size [Integer] size in bits of the underlying integer
    # @param signed [Boolean] signedness of the underlying type
    # @param big [Boolean] endianness of the underlying type
    # @return self
    def self.bitfield(name, map, size: 32, signed: false, big: nil, bit_order: :lsb, length: nil, count: nil, offset: nil, sequence: false, condition: nil, relative_offset: false, align: false, expect: nil, null_offset: 0)
      klass = Class.new(Bitfield) do |c|
        c.set_type_size(size, signed, big)
        c.set_bit_order(bit_order)
        c.set_map(map)
      end
      self.field(name, klass, length: length, count: count, offset: offset,
                 sequence: sequence, condition: condition,
                 relative_offset: relative_offset, align: align,
                 expect: expect, null_offset: null_offset)
    end

  end

  # A C-style overlaid binary union sharing a single raw byte buffer among its member fields.
  # Reading any member decodes from the shared buffer; writing re-encodes the prefix and
  # tracks the active member for cross-endian conversion.
  class Union < Structure
    attr_reader :__bytes, :__big
    attr_accessor :__active

    # @!visibility private
    def self.inherited(subclass)
      super
      subclass.instance_variable_set(:@union_size, nil)
    end

    def initialize
      super
      @__bytes = "\x00".b * self.class.union_size
      @__big = LibBin::default_big?
      @__active = nil
      @__dirty_field = nil
      @__dirty_val = nil
      @__dirty_init_bytes = nil
    end

    # @!visibility private
    def __init_from_raw(bytes, big)
      @__bytes = bytes
      @__big = !!big
      @__active = nil
      @__dirty_field = nil
      @__dirty_val = nil
      @__dirty_init_bytes = nil
      self
    end

    # @!visibility private
    def __flush_dirty
      return unless @__dirty_field
      f = @__dirty_field
      val = @__dirty_val
      init_bytes = @__dirty_init_bytes
      @__dirty_field = nil
      @__dirty_val = nil
      @__dirty_init_bytes = nil
      return if val.nil?
      cur_bytes = __encode_field_bytes(f, val, @__big)
      if init_bytes.nil? || cur_bytes != init_bytes
        __write_prefix_bytes(cur_bytes)
        @__active = f.name.to_sym
      end
    end

    # Define a union member sharing offset 0 (or embed an anonymous {Structure}/{Union} when +name+ is nil).
    def self.field(name, type = FIELD_TYPE_UNSET, length: nil, count: nil, offset: nil,
                   sequence: false, condition: nil, relative_offset: false,
                   align: false, expect: nil, null_offset: 0)
      if type.equal?(FIELD_TYPE_UNSET)
        if name.is_a?(Class) && name < LibBin::Structure
          type = name
          name = nil
        else
          raise ArgumentError, "wrong number of arguments (given 1, expected 2)"
        end
      end

      if name.nil?
        unless type.is_a?(Class) && type < LibBin::Structure
          raise ArgumentError, "anonymous Union member must be a LibBin::Structure or LibBin::Union class"
        end
        if count || length
          raise ArgumentError, "anonymous embedded structure/union cannot have count or length"
        end
        hidden = :"__anon_#{@fields.length}"
        self.field(hidden, type, offset: offset, sequence: sequence,
                   condition: condition, relative_offset: relative_offset,
                   align: align, expect: expect, null_offset: null_offset)
        type.__promoted_accessors.each do |mname|
          msetter = :"#{mname}="
          define_method(mname) do
            send(hidden).public_send(mname)
          end
          define_method(msetter) do |val|
            sub = send(hidden)
            sub.public_send(msetter, val)
            send(:"#{hidden}=", sub)
            val
          end
        end
        return self
      end

      align = resolve_align(type, align)
      f = Field::new(name, type, length, count, offset, sequence,
                     condition, relative_offset, align, expect, null_offset)
      set_fields_array(@fields + [f])
      @union_size = nil

      mname = name.to_sym
      define_method(mname) do
        if @__dirty_field.equal?(f)
          return @__dirty_val
        end
        __flush_dirty
        val, consumed = __decode_field_value(f, @__bytes, @__big)
        if val.is_a?(Structure) || val.is_a?(Structure::Bitfield) || val.is_a?(Array)
          @__dirty_field = f
          @__dirty_val = val
          @__dirty_init_bytes = consumed
        end
        val
      end

      define_method(:"#{mname}=") do |val|
        @__dirty_field = nil
        @__dirty_val = nil
        @__dirty_init_bytes = nil
        encoded = __encode_field_bytes(f, val, @__big)
        __write_prefix_bytes(encoded)
        @__active = mname
        val
      end
      self
    end

    class << self
      alias register_field field
    end

    # Build a sample instance with nested non-conditional structures populated for static sizing.
    def self.sample_instance(klass)
      inst = klass.new
      klass.fields.each do |fld|
        next unless fld.name && fld.condition.nil?
        ft = fld.type
        if ft.is_a?(Class) && ft <= Union
          cnt = fld.count.is_a?(Integer) ? fld.count : nil
          len = fld.length.is_a?(Integer) ? fld.length : nil
          val = cnt ? Array.new(cnt) { ft.new } : (len ? Array.new(len) { ft.new } : ft.new)
          inst.public_send(:"#{fld.name}=", val)
        elsif ft.is_a?(Class) && ft < Structure
          cnt = fld.count.is_a?(Integer) ? fld.count : nil
          len = fld.length.is_a?(Integer) ? fld.length : nil
          val = cnt ? Array.new(cnt) { sample_instance(ft) } : (len ? Array.new(len) { sample_instance(ft) } : sample_instance(ft))
          inst.public_send(:"#{fld.name}=", val)
        end
      end
      inst
    end
    private_class_method :sample_instance

    # Compute the byte size of one field inside the union.
    def self.field_byte_size(f)
      t = f.type
      raise ArgumentError, "Union member #{f.name} cannot have dynamic Proc type" if t.is_a?(Proc)
      raise ArgumentError, "Union member #{f.name} cannot have dynamic Proc length" if f.length.is_a?(Proc)
      raise ArgumentError, "Union member #{f.name} cannot have dynamic Proc count" if f.count.is_a?(Proc)

      elem_size =
        if t.is_a?(Class) && t <= Union
          f.length ? t.union_size * Integer(f.length) : t.union_size
        elsif t.is_a?(Class) && t <= Structure
          base = sample_instance(t).__size
          f.length ? base * Integer(f.length) : base
        else
          t.size(nil, 0, nil, nil, f.length)
        end
      cnt = f.count ? Integer(f.count) : 1
      off = f.offset.is_a?(Integer) ? f.offset : 0
      off + elem_size * cnt
    end
    private_class_method :field_byte_size

    # Maximum byte size across all union members.
    # @return [Integer]
    def self.union_size
      return @union_size if defined?(@union_size) && @union_size
      sz = @fields.empty? ? 0 : @fields.map { |f| field_byte_size(f) }.max
      @union_size = sz if !defined?(Ractor) || Ractor.current == Ractor.main
      sz
    end

    # Return the size of the union (or vector of unions).
    def self.size(value = nil, offset = 0, parent = nil, index = nil, length = nil)
      sz = union_size
      return sz unless length
      len = Integer(length)
      raise ArgumentError, "length must be non-negative: #{len}" if len < 0
      sz * len
    end

    # Return a single contiguous shape covering the union (never overlapping member spans).
    def self.shape(value = nil, previous_offset = 0, parent = nil, index = nil, kind = DataShape, length = nil)
      previous_offset ||= 0
      kind ||= DataShape
      sz = union_size
      if length
        len = Integer(length)
        raise ArgumentError, "length must be non-negative: #{len}" if len < 0
        return nil if sz == 0 || len == 0
        pos = previous_offset
        shapes = len.times.collect do
          sh = kind.new(pos, pos + sz - 1)
          pos += sz
          sh
        end
        return kind.new(shapes)
      end
      return nil if sz == 0
      kind.new(previous_offset, previous_offset + sz - 1)
    end

    # Instance shape delegate so Structure#__shape treats nested Union as one contiguous span.
    def __shape(previous_offset = 0, parent = nil, index = nil, kind = DataShape)
      self.class.shape(self, previous_offset, parent, index, kind)
    end

    # Load a union (or array of unions when +length+ is given).
    def self.load(input, input_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
      ibig = input_big.nil? ? LibBin::default_big? : !!input_big
      sz = union_size
      if length
        len = Integer(length)
        raise ArgumentError, "length must be non-negative: #{len}" if len < 0
        return [] if len == 0
        return len.times.collect { new } if sz == 0
        raw = Str.load(input, ibig, parent, index, sz * len)
        return len.times.collect do |i|
          obj = allocate
          obj.__init_from_raw(raw.byteslice(i * sz, sz), ibig)
        end
      end
      return new if sz == 0
      raw = Str.load(input, ibig, parent, index, sz)
      obj = allocate
      obj.__init_from_raw(raw, ibig)
    end

    # Dump a union (or array of unions when +length+ is given).
    def self.dump(value, output, output_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
      obig = output_big.nil? ? LibBin::default_big? : !!output_big
      sz = union_size
      if length
        len = Integer(length)
        raise ArgumentError, "length must be non-negative: #{len}" if len < 0
        raise TypeError, "no implicit conversion of #{value.class} into Array" unless value.is_a?(Array)
        raise ArgumentError, "array too short for length: got #{value.length} needed #{len}" if value.length < len
        if sz > 0 && len > 0
          buf = String.new(capacity: sz * len)
          len.times { |i| buf << encode_instance(value[i], obig, sz) }
          Str.dump(buf, output, obig, parent, index, sz * len)
        end
      elsif sz > 0
        buf = encode_instance(value, obig, sz)
        Str.dump(buf, output, obig, parent, index, sz)
      end
      nil
    end

    # Convert a union between endiannesses.
    def self.convert(input, output, input_big = LibBin::default_big?, output_big = !input_big, parent = nil, index = nil, length = nil)
      ibig = input_big.nil? ? LibBin::default_big? : !!input_big
      obig = output_big.nil? ? !ibig : !!output_big
      val = load(input, ibig, parent, index, length)
      dump(val, output, obig, parent, index, length)
      val
    end

    def self.encode_instance(val, obig, sz)
      return "\x00".b * sz if val.nil?
      val.__flush_dirty
      if val.__big == obig || @fields.empty?
        raw = val.__bytes
        return raw.bytesize == sz ? raw : (raw + "\x00".b * sz).byteslice(0, sz)
      end
      active = val.__active || @fields.first.name.to_sym
      f = @fields.find { |fld| fld.name && fld.name.to_sym == active } || @fields.first
      decoded, _ = val.send(:__decode_field_value, f, val.__bytes, val.__big)
      encoded = val.send(:__encode_field_bytes, f, decoded, obig)
      if encoded.bytesize >= sz
        encoded.byteslice(0, sz)
      else
        encoded + "\x00".b * (sz - encoded.bytesize)
      end
    end
    private_class_method :encode_instance

    private

    def __decode_field_value(f, bytes, big)
      sio = StringIO.new(bytes)
      __set_load_state(sio, big, nil, nil)
      begin
        val = __load_field(f)
        [val, bytes.byteslice(0, sio.pos)]
      ensure
        __unset_load_state
      end
    end

    def __encode_field_bytes(f, val, big)
      sio = StringIO.new("".b)
      __set_dump_state(sio, big, nil, nil)
      begin
        __dump_field(val, f)
      ensure
        __unset_dump_state
      end
      sio.string
    end

    def __write_prefix_bytes(encoded)
      sz = self.class.union_size
      @__bytes = "\x00".b * sz unless @__bytes.bytesize >= sz
      n = encoded.bytesize
      @__bytes[0, n] = encoded
    end
  end

end
