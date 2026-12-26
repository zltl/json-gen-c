# Homebrew formula for json-gen-c
# Install via tap: brew install zltl/tap/json-gen-c
#
# To set up the tap repository, create a GitHub repo named
# "homebrew-tap" under the zltl org/user with this file at
# Formula/json-gen-c.rb

class JsonGenC < Formula
  desc "Schema-first JSON, MessagePack, and CBOR code generator for C/C++/Rust/Go"
  homepage "https://github.com/zltl/json-gen-c"
  url "https://github.com/zltl/json-gen-c/archive/refs/tags/v1.2.0.tar.gz"
  # TODO: Update sha256 after publishing the v1.2.0 release tarball
  sha256 "PLACEHOLDER_SHA256"
  license "GPL-3.0-or-later"
  head "https://github.com/zltl/json-gen-c.git", branch: "main"

  on_linux do
    depends_on "xxd" => :build
  end

  def install
    system "make", "-j#{ENV.make_jobs}"
    system "make", "install", "PREFIX=#{prefix}", "DESTDIR="
  end

  test do
    assert_match version.to_s, shell_output("#{bin}/json-gen-c --version")

    # Verify schema validation and standalone code generation
    (testpath/"test.json-gen-c").write <<~SCHEMA
      struct Point {
        int x;
        int y;
      };
    SCHEMA
    system bin/"json-gen-c", "--validate-only", "-in", testpath/"test.json-gen-c"
    system bin/"json-gen-c", "-in", testpath/"test.json-gen-c",
                             "-out", testpath/"gen"
    assert_predicate testpath/"gen/json.gen.h", :exist?
    assert_predicate testpath/"gen/json.gen.c", :exist?
    assert_predicate testpath/"gen/sstr.h", :exist?
    assert_predicate testpath/"gen/sstr.c", :exist?

    (testpath/"main.c").write <<~C
      #include <stdio.h>
      #include "json.gen.h"
      int main(void) {
        struct Point p;
        Point_init(&p);
        p.x = 3;
        p.y = 4;
        sstr_t out = sstr_new();
        int rc = json_marshal_Point(&p, out);
        printf("%s\\n", sstr_cstr(out));
        sstr_free(out);
        Point_clear(&p);
        return rc;
      }
    C
    system ENV.cc, "-std=c11", "-I#{testpath}/gen",
           testpath/"main.c", testpath/"gen/json.gen.c", testpath/"gen/sstr.c",
           "-o", testpath/"test_bin"
    assert_equal "{\"x\":3,\"y\":4}\n", shell_output(testpath/"test_bin")
  end
end
