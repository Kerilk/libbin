[ File.expand_path('../lib', __dir__), File.expand_path('../ext/libbin', __dir__) ].each do |dir|
  $LOAD_PATH.unshift(dir) if File.directory?(dir) && !$LOAD_PATH.include?(dir)
end

require 'minitest/autorun'
require 'libbin'
require 'stringio'

module LibBinTestHelpers
  def silence_output(&block)
    LibBin.with_output(nil, &block)
  end

  def with_silenced_experimental_warning
    if defined?(Warning) && Warning.respond_to?(:[]) && Warning.respond_to?(:[]=)
      old = Warning[:experimental]
      Warning[:experimental] = false
      begin
        yield
      ensure
        Warning[:experimental] = old
      end
    else
      yield
    end
  end
end

Minitest::Test.include(LibBinTestHelpers)
