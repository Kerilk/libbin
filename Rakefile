require 'rake/testtask'
require 'rake/clean'

EXT_DIR = File.expand_path('ext/libbin', __dir__)
MAKE = ENV['MAKE'] || 'make'

CLEAN.include(
  File.join(EXT_DIR, '*.o'),
  File.join(EXT_DIR, '*.so'),
  File.join(EXT_DIR, '*.bundle'),
  File.join(EXT_DIR, '*.dll'),
  File.join(EXT_DIR, 'Makefile'),
  File.join(EXT_DIR, 'mkmf.log')
)
CLOBBER.include('pkg', '*.gem')

desc 'Build the libbin_c native extension'
task :compile do
  Dir.chdir(EXT_DIR) do
    ruby 'extconf.rb'
    sh MAKE
  end
end

Rake::TestTask.new(:test) do |t|
  t.libs << 'lib' << 'ext/libbin' << 'test'
  t.test_files = FileList['test/test_*.rb']
  t.warning = false
end

task test: :compile
task default: :test
