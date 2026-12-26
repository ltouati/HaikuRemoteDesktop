/*
 * Host unit tests for Iteration 1 pure logic:
 *   - FileBrowserUtils (path confinement, traversal/symlink blocking, filename sanitization)
 *   - QualityProfile (presets, manual bitrate override, RTT congestion bounds)
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string>

#include "FileBrowserUtils.h"
#include "QualityProfile.h"

static void
TestQualityProfile() {
    QualityState st;
    assert(st.preset == QUALITY_BALANCED);
    assert(st.manualBitrateKbps == 0);
    assert(st.EffectiveBitrateKbps() == 4000);
    assert(!st.IsManual());

    // Sharp Text preset raises target & ceiling
    st.SetPreset("sharp");
    assert(st.preset == QUALITY_SHARP);
    assert(st.EffectiveBitrateKbps() == 12000);
    assert(st.MaxBitrateKbps() == 25000);
    assert(st.MinBitrateKbps() == 2000);

    // Low Bandwidth preset lowers target & ceiling
    st.SetPreset("low");
    assert(st.preset == QUALITY_LOW);
    assert(st.EffectiveBitrateKbps() == 1200);
    assert(st.MaxBitrateKbps() == 4000);
    assert(st.MinBitrateKbps() == 300);

    // Unknown preset falls back to balanced
    st.SetPreset("unknown_xyz");
    assert(st.preset == QUALITY_BALANCED);

    // RTT congestion adaptation respects preset bounds
    st.SetPreset("sharp");
    int32_t next = st.AdaptForRtt(20); // low RTT -> increase
    assert(next > 12000 && next <= 25000);
    int32_t backedOff = st.AdaptForRtt(250); // high RTT -> decrease
    assert(backedOff < next && backedOff >= 2000);

    // Manual override pins bitrate and disables RTT adaptation
    st.SetManualBitrate(15000);
    assert(st.IsManual());
    assert(st.EffectiveBitrateKbps() == 15000);
    assert(st.AdaptForRtt(300) == 15000);
    assert(st.AdaptForRtt(5) == 15000);

    // Clamping extremes
    st.SetManualBitrate(999999);
    assert(st.EffectiveBitrateKbps() == 30000);
    st.SetManualBitrate(10);
    assert(st.EffectiveBitrateKbps() == 250);

    // Returning to auto (0)
    st.SetManualBitrate(0);
    assert(!st.IsManual());
    assert(st.EffectiveBitrateKbps() == 12000);

    printf("[PASS] TestQualityProfile\n");
}

static void
TestFileBrowserUtils() {
    char tmpl[] = "/tmp/hrd_fb_test_XXXXXX";
    char *rootDir = mkdtemp(tmpl);
    assert(rootDir != nullptr);

    char outsideTmpl[] = "/tmp/hrd_fb_outside_XXXXXX";
    char *outsideDir = mkdtemp(outsideTmpl);
    assert(outsideDir != nullptr);

    std::string root(rootDir);
    std::string outside(outsideDir);

    // Create Desktop/sub and a symlink pointing outside root
    assert(mkdir((root + "/Desktop").c_str(), 0755) == 0);
    assert(mkdir((root + "/Desktop/sub").c_str(), 0755) == 0);
    assert(symlink(outside.c_str(), (root + "/Desktop/escape_link").c_str()) == 0);

    // Create a regular file inside Desktop and outside root
    FILE *f1 = fopen((root + "/Desktop/hello.txt").c_str(), "wb");
    assert(f1 != nullptr);
    fwrite("hi", 1, 2, f1);
    fclose(f1);

    FILE *f2 = fopen((outside + "/secret.txt").c_str(), "wb");
    assert(f2 != nullptr);
    fwrite("nope", 1, 4, f2);
    fclose(f2);
    assert(symlink((outside + "/secret.txt").c_str(), (root + "/Desktop/link.txt").c_str()) == 0);

    std::string normRel, fullPath;

    // 1. Root resolution
    assert(FileBrowserUtils::ResolveDir(root, "", normRel, fullPath));
    assert(normRel == "");
    assert(fullPath == root);

    // 2. Nested subdir resolution + slash cleanup
    assert(FileBrowserUtils::ResolveDir(root, "/Desktop//sub/", normRel, fullPath));
    assert(normRel == "Desktop/sub");
    assert(fullPath == root + "/Desktop/sub");

    // 3. Parent traversal blocked
    assert(!FileBrowserUtils::ResolveDir(root, "../", normRel, fullPath));
    assert(!FileBrowserUtils::ResolveDir(root, "Desktop/../../etc", normRel, fullPath));
    assert(!FileBrowserUtils::ResolveDir(root, "Desktop/sub/..", normRel, fullPath));

    // 4. Symlink directory escape blocked
    assert(!FileBrowserUtils::ResolveDir(root, "Desktop/escape_link", normRel, fullPath));

    // 5. Filename sanitization
    assert(FileBrowserUtils::SanitizeName("report.pdf") == "report.pdf");
    assert(FileBrowserUtils::SanitizeName("../../../etc/passwd") == "etcpasswd");
    assert(FileBrowserUtils::SanitizeName("...hidden") == "hidden");
    assert(FileBrowserUtils::SanitizeName("..") == "");
    assert(FileBrowserUtils::SanitizeName("a/b\\c\n.txt") == "abc.txt");

    // 6. Regular file download/upload path resolution
    std::string filePath;
    assert(FileBrowserUtils::ResolveFileInDir(root, "Desktop", "hello.txt", true, filePath));
    assert(filePath == root + "/Desktop/hello.txt");

    // 7. Symlink file blocked for both download and upload
    assert(!FileBrowserUtils::ResolveFileInDir(root, "Desktop", "link.txt", true, filePath));
    assert(!FileBrowserUtils::ResolveFileInDir(root, "Desktop", "link.txt", false, filePath));

    // 8. New file upload allowed when parent dir is valid
    assert(FileBrowserUtils::ResolveFileInDir(root, "Desktop/sub", "new_upload.bin", false, filePath));
    assert(filePath == root + "/Desktop/sub/new_upload.bin");

    // 9. Parent path helper
    assert(FileBrowserUtils::ParentRelDir("") == "");
    assert(FileBrowserUtils::ParentRelDir("Desktop") == "");
    assert(FileBrowserUtils::ParentRelDir("Desktop/sub") == "Desktop");

    // Cleanup
    unlink((root + "/Desktop/link.txt").c_str());
    unlink((root + "/Desktop/hello.txt").c_str());
    unlink((root + "/Desktop/escape_link").c_str());
    rmdir((root + "/Desktop/sub").c_str());
    rmdir((root + "/Desktop").c_str());
    rmdir(root.c_str());
    unlink((outside + "/secret.txt").c_str());
    rmdir(outside.c_str());

    printf("[PASS] TestFileBrowserUtils\n");
}

int main() {
    TestQualityProfile();
    TestFileBrowserUtils();
    printf("ALL ITERATION 1 C++ UNIT TESTS PASSED\n");
    return 0;
}
