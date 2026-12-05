[ '../lib', 'lib', '../ext/libbin', 'ext/libbin' ].each { |d| $:.unshift(d) if File::directory?(d) }
require 'minitest/autorun'
require 'libbin'
warn_level = $VERBOSE
$VERBOSE = nil
require 'float-formats'
$VERBOSE = warn_level

Flt::IEEE.binary :IEEE_binary16_pg, significand: 9, exponent: 6, bias: 47
Flt::IEEE.binary :IEEE_binary16_pg_BE, significand: 9, exponent: 6, bias: 47, endianness: :big_endian

class LibBinHalfTest < Minitest::Test

  # Exact mathematical IEEE-754 binary16 round-to-nearest-even oracle using Rational.
  def ieee_encode_ref(x, exp_bits:, mant_bits:, bias:)
    max_e = (1 << exp_bits) - 1
    inf_bits = max_e << mant_bits
    qnan_bits = inf_bits | (1 << (mant_bits - 1))
    raw64 = [x.to_f].pack("G").unpack1("Q>")
    sign = ((raw64 >> 63) & 1) << 15

    return sign | qnan_bits if x.to_f.nan?
    return sign | inf_bits if x.to_f.infinite?
    return sign if x == 0.0

    r = x.to_f.abs.to_r
    min_sub_exp = 1 - bias - mant_bits
    min_norm = Rational(1, 1 << (bias - 1))

    if r < min_norm
      scaled = r * (1 << (-min_sub_exp))
      q = scaled.round(half: :even)
      return sign | q
    end

    e = Math.frexp(x.to_f.abs)[1] - 1
    h_exp = e + bias
    return sign | inf_bits if h_exp >= max_e

    shift = mant_bits - e
    scaled = shift >= 0 ? r * (1 << shift) : r / (1 << (-shift))
    q = scaled.round(half: :even)
    if q == (1 << (mant_bits + 1))
      q >>= 1
      h_exp += 1
      return sign | inf_bits if h_exp >= max_e
    end
    mant = q - (1 << mant_bits)
    sign | (h_exp << mant_bits) | mant
  end

  def test_half
    nan = "\x00\x7e".b
    nans = "\x00\xfe".b
    256.times do |i|
      256.times do |j|
        str = [j, i].pack("CC")
        val = LibBin::half_from_string(str, "S<")
        if val.nan? && (i & 0x80 == 0)
          assert_equal(nan, LibBin::half_to_string(val, "S<"))
          assert(Flt::IEEE_binary16.from_bytes(str).to(Float).nan?)
        elsif val.nan?
          assert_equal(nans, LibBin::half_to_string(val, "S<"))
          assert(Flt::IEEE_binary16.from_bytes(str).to(Float).nan?)
        else
          assert_equal(str, LibBin::half_to_string(val, "S<"))
          assert_equal(val, Flt::IEEE_binary16.from_bytes(str).to(Float))
        end
      end
    end
  end

  def test_pghalf
    nan = "\x00\x7f".b
    nans = "\x00\xff".b
    256.times do |i|
      256.times do |j|
        str = [j, i].pack("CC")
        val = LibBin::pghalf_from_string(str, "S<")
        if val.nan? && (i & 0x80 == 0)
          assert_equal(nan, LibBin::pghalf_to_string(val, "S<"))
          assert(Flt::IEEE_binary16_pg.from_bytes(str).to(Float).nan?)
        elsif val.nan?
          assert_equal(nans, LibBin::pghalf_to_string(val, "S<"))
          assert(Flt::IEEE_binary16_pg.from_bytes(str).to(Float).nan?)
        else
          assert_equal(str, LibBin::pghalf_to_string(val, "S<"))
          assert_equal(val, Flt::IEEE_binary16_pg.from_bytes(str).to(Float))
        end
      end
    end
  end

  def test_half_big
    nan = "\x7e\x00".b
    nans = "\xfe\x00".b
    256.times do |i|
      256.times do |j|
        str = [i, j].pack("CC")
        val = LibBin::half_from_string(str, "S>")
        if val.nan? && (i & 0x80 == 0)
          assert_equal(nan, LibBin::half_to_string(val, "S>"))
          assert(Flt::IEEE_binary16_BE.from_bytes(str).to(Float).nan?)
        elsif val.nan?
          assert_equal(nans, LibBin::half_to_string(val, "S>"))
          assert(Flt::IEEE_binary16_BE.from_bytes(str).to(Float).nan?)
        else
          assert_equal(str, LibBin::half_to_string(val, "S>"))
          assert_equal(val, Flt::IEEE_binary16_BE.from_bytes(str).to(Float))
        end
      end
    end
  end

  def test_pghalf_big
    nan = "\x7f\x00".b
    nans = "\xff\x00".b
    256.times do |i|
      256.times do |j|
        str = [i, j].pack("CC")
        val = LibBin::pghalf_from_string(str, "S>")
        if val.nan? && (i & 0x80 == 0)
          assert_equal(nan, LibBin::pghalf_to_string(val, "S>"))
          assert(Flt::IEEE_binary16_pg_BE.from_bytes(str).to(Float).nan?)
        elsif val.nan?
          assert_equal(nans, LibBin::pghalf_to_string(val, "S>"))
          assert(Flt::IEEE_binary16_pg_BE.from_bytes(str).to(Float).nan?)
        else
          assert_equal(str, LibBin::pghalf_to_string(val, "S>"))
          assert_equal(val, Flt::IEEE_binary16_pg_BE.from_bytes(str).to(Float))
        end
      end
    end
  end

  def test_half_rounding
    values = [
      # Exact ties (ties-to-even)
      1.0 + 2.0**-11,                 # tie between 0x3c00 (even) and 0x3c01 -> 0x3c00
      1.0 + 3.0 * 2.0**-11,           # tie between 0x3c01 (odd) and 0x3c02  -> 0x3c02
      # Double-rounding traps (double -> float -> half would round wrong)
      1.0 + 2.0**-11 - 2.0**-30,
      1.0 + 3.0 * 2.0**-11 - 2.0**-30,
      1.0 + 2.0**-11 + 2.0**-30,
      # Subnormal rounding & subnormal->normal carry boundary
      2.0**-25,                       # exact tie to 0 (even) -> 0x0000
      2.0**-25 + 2.0**-30,            # just above tie -> 0x0001
      2.0**-25 - 2.0**-30,            # just below tie -> 0x0000
      3.0 * 2.0**-25,                 # exact tie between 0x0001 (odd) and 0x0002 -> 0x0002
      (2.0**-15) * (2.0 - 2.0**-23),  # subnormal -> normal carry -> 0x0400
      2.0**-14 - 2.0**-25,            # exact tie between 0x03ff (odd) and 0x0400 (even) -> 0x0400
      2.0**-14 - 2.0**-25 - 2.0**-40, # just below tie -> 0x03ff
      # Deep underflow (previously triggered shift-count UB)
      2.0**-26,
      2.0**-40,
      2.0**-111,
      2.0**-1000,
      Float::MIN,
      Float::MIN / 2.0,
      # Overflow boundary
      65504.0,
      65519.0,
      65519.999999,
      65520.0,
      65536.0,
      Float::INFINITY,
      0.0,
    ]

    values.each do |v|
      [v, -v].each do |x|
        expected = ieee_encode_ref(x, exp_bits: 5, mant_bits: 10, bias: 15)
        assert_equal([expected].pack("S<"), LibBin::half_to_string(x, "S<"), "half LE mismatch for #{x.inspect}")
        assert_equal([expected].pack("S>"), LibBin::half_to_string(x, "S>"), "half BE mismatch for #{x.inspect}")
        # Cross-check directly against float-formats where float-formats 0.4.1
        # does not hang (subnormal->normal exact tie) or crash (overflow to Inf).
        if x.finite? && x.abs < 65520.0 && x.abs != (2.0**-14 - 2.0**-25) && (x == 0.0 || x.abs >= 2.0**-120)
          flt_in = (x == 0.0) ? x : x.to_r
          assert_equal(Flt::IEEE_binary16.from(flt_in).to_bytes, LibBin::half_to_string(x, "S<"), "float-formats LE mismatch for #{x.inspect}")
          assert_equal(Flt::IEEE_binary16_BE.from(flt_in).to_bytes, LibBin::half_to_string(x, "S>"), "float-formats BE mismatch for #{x.inspect}")
        end
      end
    end
  end

  def test_pghalf_rounding
    values = [
      # Exact ties (ties-to-even)
      1.0 + 2.0**-10,                 # tie between 0x5e00 (even) and 0x5e01 -> 0x5e00
      1.0 + 3.0 * 2.0**-10,           # tie between 0x5e01 (odd) and 0x5e02  -> 0x5e02
      # Double-rounding traps
      1.0 + 2.0**-10 - 2.0**-30,
      1.0 + 3.0 * 2.0**-10 - 2.0**-30,
      1.0 + 2.0**-10 + 2.0**-30,
      # Subnormal rounding & subnormal->normal carry boundary
      2.0**-56,                       # exact tie to 0 (even) -> 0x0000
      2.0**-56 + 2.0**-62,            # just above tie -> 0x0001
      2.0**-56 - 2.0**-62,            # just below tie -> 0x0000
      3.0 * 2.0**-56,                 # exact tie between 0x0001 (odd) and 0x0002 -> 0x0002
      (2.0**-47) * (2.0 - 2.0**-23),  # subnormal -> normal carry -> 0x0200
      2.0**-46 - 2.0**-56,            # exact tie between 0x01ff (odd) and 0x0200 (even) -> 0x0200
      2.0**-46 - 2.0**-56 - 2.0**-70, # just below tie -> 0x01ff
      # Deep underflow
      2.0**-57,
      2.0**-111,
      2.0**-1000,
      Float::MIN,
      Float::MIN / 2.0,
      # Overflow boundary (max normal is 65472.0 = 0x7dff, midpoint to Inf is 65504.0)
      65472.0,
      65503.0,
      65503.999999,
      65504.0,
      65536.0,
      Float::INFINITY,
      0.0,
    ]

    values.each do |v|
      [v, -v].each do |x|
        expected = ieee_encode_ref(x, exp_bits: 6, mant_bits: 9, bias: 47)
        assert_equal([expected].pack("S<"), LibBin::pghalf_to_string(x, "S<"), "pghalf LE mismatch for #{x.inspect}")
        assert_equal([expected].pack("S>"), LibBin::pghalf_to_string(x, "S>"), "pghalf BE mismatch for #{x.inspect}")
        # Cross-check directly against float-formats where float-formats 0.4.1
        # does not hang (subnormal->normal exact tie) or crash (overflow to Inf).
        if x.finite? && x.abs < 65504.0 && x.abs != (2.0**-46 - 2.0**-56) && (x == 0.0 || x.abs >= 2.0**-120)
          flt_in = (x == 0.0) ? x : x.to_r
          assert_equal(Flt::IEEE_binary16_pg.from(flt_in).to_bytes, LibBin::pghalf_to_string(x, "S<"), "float-formats LE mismatch for #{x.inspect}")
          assert_equal(Flt::IEEE_binary16_pg_BE.from(flt_in).to_bytes, LibBin::pghalf_to_string(x, "S>"), "float-formats BE mismatch for #{x.inspect}")
        end
      end
    end
  end

  def test_half_and_pghalf_midpoint_sweep
    # Sweep midpoints (+/- 1 double ULP) across every subnormal and normal exponent
    (-26..16).each do |exp|
      ulp = 2.0**(exp < -14 ? -24 : exp - 10)
      [0, 1, 2, 3, 511, 512, 1022, 1023].each do |m|
        base = (exp < -14 ? m * ulp : (1.0 + m / 1024.0) * (2.0**exp))
        mid = base + ulp / 2.0
        [mid.prev_float, mid, mid.next_float].each do |x|
          next unless x.finite?
          exp_pos = ieee_encode_ref(x, exp_bits: 5, mant_bits: 10, bias: 15)
          exp_neg = ieee_encode_ref(-x, exp_bits: 5, mant_bits: 10, bias: 15)
          assert_equal([exp_pos].pack("S<"), LibBin::half_to_string(x, "S<"), "half sweep mismatch for #{x.inspect}")
          assert_equal([exp_neg].pack("S<"), LibBin::half_to_string(-x, "S<"), "half sweep mismatch for #{(-x).inspect}")
        end
      end
    end

    (-57..16).each do |exp|
      ulp = 2.0**(exp < -46 ? -55 : exp - 9)
      [0, 1, 2, 3, 255, 256, 510, 511].each do |m|
        base = (exp < -46 ? m * ulp : (1.0 + m / 512.0) * (2.0**exp))
        mid = base + ulp / 2.0
        [mid.prev_float, mid, mid.next_float].each do |x|
          next unless x.finite?
          exp_pos = ieee_encode_ref(x, exp_bits: 6, mant_bits: 9, bias: 47)
          exp_neg = ieee_encode_ref(-x, exp_bits: 6, mant_bits: 9, bias: 47)
          assert_equal([exp_pos].pack("S<"), LibBin::pghalf_to_string(x, "S<"), "pghalf sweep mismatch for #{x.inspect}")
          assert_equal([exp_neg].pack("S<"), LibBin::pghalf_to_string(-x, "S<"), "pghalf sweep mismatch for #{(-x).inspect}")
        end
      end
    end
  end

  def test_numeric_inputs_accepted
    assert_equal(LibBin::half_to_string(1.0, "S<"), LibBin::half_to_string(1, "S<"))
    assert_equal(LibBin::pghalf_to_string(1.0, "S<"), LibBin::pghalf_to_string(1, "S<"))
    assert_raises(TypeError) { LibBin::half_to_string("1.0", "S<") }
    assert_raises(TypeError) { LibBin::pghalf_to_string("1.0", "S<") }
  end

end
