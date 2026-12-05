Gem::Specification.new do |s|
  s.name = 'libbin'
  s.version = "2.0.0"
  s.author = "Brice Videau"
  s.email = "brice.videau@gmail.com"
  s.homepage = "https://github.com/kerilk/libbin"
  s.summary = "Library for loading and converting binary files"
  s.description = "Read, write and convert Binary data in Ruby."
  s.files = Dir['libbin.gemspec', 'LICENSE', 'README.md', 'lib/**/*.rb', 'ext/libbin/extconf.rb', 'ext/libbin/*.c', 'ext/libbin/*.h']
  s.extensions << 'ext/libbin/extconf.rb'
  s.license = 'BSD-2-Clause'
  s.required_ruby_version = '>= 2.7.0'
  s.metadata = {
    'homepage_uri'      => s.homepage,
    'source_code_uri'   => s.homepage,
    'documentation_uri' => 'https://kerilk.github.io/libbin/',
    'bug_tracker_uri'   => "#{s.homepage}/issues",
  }
  s.add_development_dependency 'float-formats', '~> 0.3', '>= 0.3.0'
  s.add_development_dependency 'minitest', '~> 5.0'
  s.add_development_dependency 'rake', '~> 13.0'
end
