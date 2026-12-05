module LibBin

  # Refinement to Range allowing reducing ranges through the + operator.
  module RangeRefinement
    refine Range do
      # Union of two ranges.
      # @return [Range]
      def +(other)
        return other.dup unless min
        return self.dup unless other.min
        Range.new(min <= other.min ? min : other.min,
                  max >= other.max ? max : other.max)
      end
    end
  end

  # Class that can be used to get the shape of a {Structure} or of a {Structure::Scalar}.
  class DataRange
    using RangeRefinement
    attr_reader :range

    # @overload initialize(min, max)
    #   Create a new shape starting at +min+ and ending at +max+.
    #   This shape has no members.
    #   @param min [Integer] start of the shape
    #   @param max [Integer] end of the shape
    #   @return [DataShape] a new DataShape
    # @overload initialize(members)
    #   Creates a new shape by reducing the shape of its members.
    #   @param members [DataShape] the members composing the shape
    #   @return [DataShape] a new DataShape
    def initialize(*args)
      if args.length == 2
        @range = Range.new(args[0], args[1])
      else
        list = args[0].kind_of?(Hash) ? args[0].values : args[0]
        @range = list.compact.collect(&:range).compact.reduce(:+)
      end
    end

    # Return the beginning of the shape.
    # @return [Integer, nil]
    def first
      @range&.first
    end

    # Return the end of the shape.
    # @return [Integer, nil]
    def last
      @range&.last
    end

    # Return the size of the shape.
    # @return [Integer]
    def size
      @range ? @range.size : 0
    end

    # Return whether this shape represents anonymous padding.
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
  # It maintains a memory of its members.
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

    # Add method readers for members.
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
    #   Create a new shape starting at +min+ and ending at +max+.
    #   This shape has no members.
    #   @param min [Integer] start of the shape
    #   @param max [Integer] end of the shape
    #   @return [DataShape] a new DataShape
    # @overload initialize(members)
    #   Creates a new shape by reducing the shape of its members.
    #   Members can be accessed through {members}.
    #   @param members [DataShape] the members composing the shape
    #   @return [DataShape] a new DataShape
    def initialize(*args)
      @members = nil
      @members = args[0] if args.length == 1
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
        win_end = @range.last if @range && @range.size > 0 && @range.last > win_end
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
        next unless idx < n && active.length >= 2

        next_pos = events[idx][0]
        next unless next_pos > pos

        seg = pos..(next_pos - 1)
        entries = active.dup
        if !result.empty? && result.last.last + 1 == seg.first && result.last.entries == entries
          result[-1] = Overlap.new(range: (result.last.first..seg.last), entries: entries)
        else
          result << Overlap.new(range: seg, entries: entries)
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
        notes = []
        notes << "<PAD>" if r[:pad]
        if show_overlaps && !r[:gap] && !r[:pad] &&
           ov_list.any? { |ov| ov.first <= r[:last] && ov.last >= r[:first] }
          notes << "[OVERLAP]"
        end
        [start_s, end_s, r[:size].to_s, r[:label], notes.join(" ")]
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

    def anon_shape_hash?(key, val)
      key.to_s.match?(/\A__anon_\d+\z/) && val.is_a?(DataShape) && val.members.is_a?(Hash)
    end

    def collapse_array_row(arr, prefix, out)
      elems = arr.compact.select { |e| e.range && e.range.size > 0 }
      return if elems.empty?

      r = elems.map(&:range).reduce(:+)
      out << { first: r.first, last: r.last, size: r.size,
               label: "#{prefix}[0..#{elems.length - 1}] (#{elems.length}x)", pad: false, gap: false }
    end

    def collect_leaves(node, prefix, include_padding, out)
      return if node.nil?

      case node
      when Array
        node.each_with_index do |elem, i|
          collect_leaves(elem, "#{prefix}[#{i}]", include_padding, out) unless elem.nil?
        end
      when Hash
        node.each do |k, v|
          next if v.nil?
          if anon_shape_hash?(k, v)
            collect_leaves(v.members, prefix, include_padding, out)
          else
            sub_path = prefix ? "#{prefix}.#{k}" : k.to_s
            collect_leaves(v, sub_path, include_padding, out)
          end
        end
      when DataRange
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

      case node
      when Array
        if collapse_arrays
          collapse_array_row(node, prefix, out)
        else
          node.each_with_index do |elem, i|
            collect_table_rows(elem, "#{prefix}[#{i}]", depth + 1, max_depth, collapse_arrays, out) unless elem.nil?
          end
        end
      when Hash
        node.each do |k, v|
          next if v.nil?
          if anon_shape_hash?(k, v)
            collect_table_rows(v.members, prefix, depth, max_depth, collapse_arrays, out)
          else
            sub_path = prefix ? "#{prefix}.#{k}" : k.to_s
            collect_table_rows(v, sub_path, depth + 1, max_depth, collapse_arrays, out)
          end
        end
      when DataRange
        mem = node.respond_to?(:members) ? node.members : nil
        if mem.nil?
          return if prefix.nil? && !node.padding?
          r = node.range
          return if r.nil? || r.size <= 0
          out << { first: r.first, last: r.last, size: r.size,
                   label: node.padding? ? (prefix || "<PAD>") : prefix, pad: node.padding?, gap: false }
        elsif mem.is_a?(Array) && collapse_arrays
          collapse_array_row(mem, prefix, out)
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

end
