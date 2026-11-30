// SPDX-License-Identifier: AGPL-3.0-or-later
// Exercise only the packaging fragment: no SDK, compiler, or payload is invoked.
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    assert(f && fseek(f, 0, SEEK_END) == 0);
    long size = ftell(f);
    assert(size >= 0 && size < 1024 * 1024 && fseek(f, 0, SEEK_SET) == 0);
    char *text = calloc((size_t)size + 1, 1);
    assert(text && fread(text, 1, (size_t)size, f) == (size_t)size);
    assert(fclose(f) == 0);
    return text;
}

static void put(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    assert(f && fputs(text, f) >= 0 && fclose(f) == 0);
}

static int package(const char *script, const char *directory)
{
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        execlp("bash", "bash", script, directory, (char *)NULL);
        _exit(127);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status));
    return WEXITSTATUS(status);
}

static void remove_fixture(const char *path)
{
    struct stat st;
    assert(lstat(path, &st) == 0);
    if (!S_ISDIR(st.st_mode)) { assert(unlink(path) == 0); return; }
    DIR *dir = opendir(path);
    assert(dir);
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        char child[1024];
        snprintf(child, sizeof child, "%s/%s", path, entry->d_name);
        remove_fixture(child);
    }
    assert(closedir(dir) == 0 && rmdir(path) == 0);
}

static int python(const char *script, const char *first, const char *second, const char *third)
{
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        if (third) execlp("python3", "python3", "-I", script, first, second, third, (char *)NULL);
        else execlp("python3", "python3", "-I", script, first, second, (char *)NULL);
        _exit(127);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status));
    return WEXITSTATUS(status);
}

static void required_release_files(const char *directory)
{
    char *source = read_file("app/tools/build.sh");
    char *core = strstr(source, "# The core payload,");
    char *core_end = core ? strstr(core, "# Automatic controller audio") : NULL;
    char *firmware = strstr(source, "# A USB Bluetooth adapter's firmware");
    char *firmware_end = firmware ? strstr(firmware, "# Directory listing") : NULL;
    assert(core && core_end && firmware && firmware_end);
    *core_end = *firmware_end = 0;
    char runner[512], path[512];
    snprintf(runner, sizeof runner, "%s/required.sh", directory);
    FILE *f = fopen(runner, "w");
    assert(f && fputs("set -eu\nroot=\"$1/app\"\napp=\"$1/package\"\nRELEASE=1\n", f) >= 0);
    assert(fputs(core, f) >= 0 && fputs(firmware, f) >= 0 && fclose(f) == 0);
    free(source);
    const char *folders[] = {"build", ".deps", ".deps/firmware"};
    for (unsigned i = 0; i < 3; i++) {
        snprintf(path, sizeof path, "%s/%s", directory, folders[i]);
        assert(mkdir(path, 0700) == 0);
    }
    const char *required[] = {"build/dcord.elf", ".deps/firmware/rtl8761bu_fw.bin",
                              ".deps/firmware/LICENCE.rtlwifi_firmware.txt"};
    for (int missing = 0; missing < 3; missing++) {
        for (int i = 0; i < 3; i++) {
            snprintf(path, sizeof path, "%s/%s", directory, required[i]);
            put(path, "current artifact");
        }
        snprintf(path, sizeof path, "%s/%s", directory, required[missing]);
        assert(unlink(path) == 0 && package(runner, directory) != 0);
        put(path, "");
        assert(package(runner, directory) != 0);
    }
    snprintf(path, sizeof path, "%s/%s", directory, required[2]);
    put(path, "license");
    assert(package(runner, directory) == 0);
}

static void signing_validation(const char *directory)
{
    char *source = read_file("tools/sign-release.sh");
    char *begin = strstr(source, "import os, sys, zipfile\n");
    char *end = begin ? strstr(begin, "\nEOF\n") : NULL;
    assert(begin && end);
    *end = 0;
    char validator[512], generator[512], zip[512];
    snprintf(validator, sizeof validator, "%s/validate.py", directory);
    snprintf(generator, sizeof generator, "%s/generate.py", directory);
    snprintf(zip, sizeof zip, "%s/release.zip", directory);
    put(validator, begin);
    free(source);
    put(generator,
        "import sys, zipfile\n"
        "path, missing, empty = sys.argv[1:]\n"
        "names = ['eboot.bin', 'sce_sys/param.json', 'assets/dcord.elf', 'assets/ps5-discord.elf', 'version.txt',\n"
        " 'assets/dcord-overlay.elf', 'assets/dcord-overlay-restart.elf', 'assets/dcord-overlay.build',\n"
        " 'assets/dcord-capture.elf', 'assets/dcord-capture-LICENSE.txt', 'assets/controller-audio.elf',\n"
        " 'firmware/rtl8761bu_fw.bin', 'firmware/LICENCE.rtlwifi_firmware.txt']\n"
        "with zipfile.ZipFile(path, 'w') as z:\n"
        " for index, name in enumerate(names):\n"
        "  if index == int(missing): continue\n"
        "  entry = zipfile.ZipInfo('PPSA99072/' + name)\n"
        "  entry.external_attr = 0o100777 << 16\n"
        "  data = b'0.5.0' if name == 'version.txt' else b'payload'\n"
        "  z.writestr(entry, b'' if index == int(empty) else data)\n");
    assert(python(generator, zip, "-1", "-1") == 0);
    assert(python(validator, zip, "0.5.0", NULL) == 0);
    for (int i = 0; i < 13; i++) {
        char index[16];
        snprintf(index, sizeof index, "%d", i);
        assert(python(generator, zip, index, "-1") == 0);
        assert(python(validator, zip, "0.5.0", NULL) != 0);
        assert(python(generator, zip, "-1", index) == 0);
        assert(python(validator, zip, "0.5.0", NULL) != 0);
    }
}

int main(void)
{
    char *makefile = read_file("Makefile");
    char *recipe = strstr(makefile, "\nrelease:\n");
    assert(recipe);
    char *end = strstr(recipe, "\nall:");
    assert(end);
    *end = 0;
    char *clean = strstr(recipe, "$(MAKE) -C overlay clean");
    char *build = strstr(recipe, "$(MAKE) -C overlay PS5_PAYLOAD_SDK=$(abspath $(SDK)) all");
    char *test = strstr(recipe, "$(MAKE) -C overlay test");
    char *app = strstr(recipe, "cd app && RELEASE=1 $(MAKE)");
    assert(clean && build && test && app && clean < build && build < test && test < app);
    free(makefile);

    char *script = read_file("app/tools/build.sh");
    char *begin = strstr(script, "# The in-game overlay service");
    assert(begin);
    end = strstr(begin, "# Build the helper from current sources");
    assert(end);
    *end = 0;
    char directory[] = "/tmp/dcord-release-test-XXXXXX";
    assert(mkdtemp(directory));
    char path[512], runner[512];
    const char *folders[] = {"app", "overlay", "overlay/build", "package"};
    for (size_t i = 0; i < sizeof folders / sizeof *folders; i++) {
        snprintf(path, sizeof path, "%s/%s", directory, folders[i]);
        assert(mkdir(path, 0700) == 0);
    }
    snprintf(runner, sizeof runner, "%s/package.sh", directory);
    FILE *f = fopen(runner, "w");
    assert(strstr(begin, "make -C \"$root/../overlay\" all PS5_PAYLOAD_SDK="));
    assert(f && fputs("set -eu\nroot=\"$1/app\"\napp=\"$1/package\"\n"
                      "make() { printf '%s\\n' \"$*\" >>\"$root/../overlay-make.log\"; }\n", f) >= 0);
    assert(fputs(begin, f) >= 0 && fclose(f) == 0);
    free(script);

    const char *inputs[] = {"dcord-overlay-service.elf", "dcord-overlay-restart.elf", "dcord-overlay.build"};
    const char *outputs[] = {"dcord-overlay.elf", "dcord-overlay-restart.elf", "dcord-overlay.build"};
    const char *contents[] = {"current service", "current restart", "current build id"};
    assert(package(runner, directory) != 0);
    for (int missing = 0; missing < 3; missing++) {
        for (int i = 0; i < 3; i++) {
            snprintf(path, sizeof path, "%s/overlay/build/%s", directory, inputs[i]);
            put(path, contents[i]);
        }
        snprintf(path, sizeof path, "%s/overlay/build/%s", directory, inputs[missing]);
        assert(unlink(path) == 0);
        assert(package(runner, directory) != 0);
        put(path, ""); // Empty artifacts also fail closed.
        assert(package(runner, directory) != 0);
    }
    for (int i = 0; i < 3; i++) {
        snprintf(path, sizeof path, "%s/overlay/build/%s", directory, inputs[i]);
        put(path, contents[i]);
    }
    assert(package(runner, directory) == 0);
    for (int i = 0; i < 3; i++) {
        snprintf(path, sizeof path, "%s/package/assets/%s", directory, outputs[i]);
        char *copied = read_file(path);
        assert(!strcmp(copied, contents[i]));
        free(copied);
        assert(unlink(path) == 0);
        snprintf(path, sizeof path, "%s/overlay/build/%s", directory, inputs[i]);
        assert(unlink(path) == 0);
    }
    snprintf(path, sizeof path, "%s/overlay-make.log", directory);
    char *invocations = read_file(path);
    assert(strstr(invocations, "/overlay all PS5_PAYLOAD_SDK="));
    free(invocations);
    required_release_files(directory);
    signing_validation(directory);
    remove_fixture(directory);
    puts("release: overlay build/test order and required artifacts OK");
    return 0;
}
