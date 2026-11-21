// Host-only image creator/validator using the SAME LittleFS core as the firmware.
// check mounts a private memory copy and never writes back to the input image.
// The optional MARKER file selects the shipping image: create adds it as
// factory.pending; check requires that exact content. Without MARKER the image
// must have no factory marker at all (test image boots straight into setup).
#include "lfs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define SIZE 0x240000
#define MARKER_MAX 96
static unsigned char disk[SIZE];
static const char *names[] = {"font10", "font12", "font32", "font60", "font70",
  "weathericon", "weathericon32", "weathericon50", "weathericon80"};
static int rd(const struct lfs_config *c, lfs_block_t b, lfs_off_t o, void *p, lfs_size_t n) {
  if (b * c->block_size + o + n > SIZE) return LFS_ERR_IO;
  memcpy(p, disk + b * c->block_size + o, n); return 0;
}
static int wr(const struct lfs_config *c, lfs_block_t b, lfs_off_t o, const void *p, lfs_size_t n) {
  if (b * c->block_size + o + n > SIZE) return LFS_ERR_IO;
  memcpy(disk + b * c->block_size + o, p, n); return 0;
}
static int er(const struct lfs_config *c, lfs_block_t b) {
  if ((b + 1) * c->block_size > SIZE) return LFS_ERR_IO;
  memset(disk + b * c->block_size, 255, c->block_size); return 0;
}
static int sy(const struct lfs_config *c) { (void)c; return 0; }
static int fail(const char *s) { fprintf(stderr, "Resource check failed: %s\n", s); return 1; }
static int absent(lfs_t *fs, const char *name) {
  struct lfs_info info; return lfs_stat(fs, name, &info) == LFS_ERR_NOENT;
}
int main(int argc, char **argv) {
  if (argc != 4 && argc != 5) return fail("usage: create|check IMAGE RESOURCE_DIRECTORY [MARKER]");
  int create = strcmp(argv[1], "create") == 0;
  if (!create && strcmp(argv[1], "check")) return fail("invalid operation");
  char marker[MARKER_MAX]; size_t markerSize = 0;
  if (argc == 5) {
    FILE *m=fopen(argv[4], "rb"); if (!m) return fail("open marker");
    markerSize=fread(marker, 1, sizeof(marker), m); int bad=ferror(m); fclose(m);
    if (bad || markerSize == 0 || markerSize >= sizeof(marker)) return fail("marker size");
  }
  struct lfs_config cfg = {0}; lfs_t fs;
  cfg.read=rd; cfg.prog=wr; cfg.erase=er; cfg.sync=sy;
  cfg.read_size=128; cfg.prog_size=128; cfg.block_size=4096; cfg.block_count=576;
  cfg.cache_size=512; cfg.lookahead_size=128; cfg.block_cycles=512; cfg.name_max=64;
  if (create) {
    memset(disk, 255, SIZE);
    if (lfs_format(&fs, &cfg)) return fail("format memory image");
  } else {
    FILE *f=fopen(argv[2], "rb"); if (!f) return fail("open image");
    size_t n=fread(disk, 1, SIZE, f); int extra=fgetc(f); fclose(f);
    if (n != SIZE || extra != EOF) return fail("image size");
  }
  if (lfs_mount(&fs, &cfg)) return fail("LittleFS mount");
  for (size_t i=0; i<sizeof(names)/sizeof(names[0]); ++i) {
    char path[4096]; snprintf(path, sizeof(path), "%s/%s", argv[3], names[i]);
    FILE *host=fopen(path, "rb"); if (!host) return fail(names[i]);
    lfs_file_t file;
    if (lfs_file_open(&fs, &file, names[i], create ? LFS_O_WRONLY|LFS_O_CREAT|LFS_O_TRUNC : LFS_O_RDONLY)) return fail(names[i]);
    unsigned char expected[1024], actual[1024]; size_t n;
    while ((n=fread(expected, 1, sizeof(expected), host))) {
      if (create) {
        if (lfs_file_write(&fs, &file, expected, n) != (int)n) return fail(names[i]);
      } else if (lfs_file_read(&fs, &file, actual, n) != (int)n || memcmp(expected, actual, n)) return fail(names[i]);
    }
    if (ferror(host)) return fail("read resource");
    fclose(host);
    if (!create && lfs_file_read(&fs, &file, actual, 1) != 0) return fail("resource size");
    if (lfs_file_close(&fs, &file)) return fail("close resource");
  }
  if (markerSize) {
    lfs_file_t file; char actual[MARKER_MAX];
    if (lfs_file_open(&fs, &file, "factory.pending", create ? LFS_O_WRONLY|LFS_O_CREAT|LFS_O_EXCL : LFS_O_RDONLY))
      return fail("factory.pending");
    if (create) {
      if (lfs_file_write(&fs, &file, marker, markerSize) != (int)markerSize) return fail("write marker");
    } else if (lfs_file_read(&fs, &file, actual, sizeof(actual)) != (int)markerSize ||
               memcmp(marker, actual, markerSize)) return fail("marker content");
    if (lfs_file_close(&fs, &file)) return fail("close marker");
  } else if (!absent(&fs, "factory.pending")) return fail("unexpected factory.pending");
  // Firmware refuses a shipment beside user configuration or a second marker.
  static const char *forbidden[] = {"factory.sleeping", "config.json", "config.bak", "config.tmp"};
  for (size_t i=0; i<sizeof(forbidden)/sizeof(forbidden[0]); ++i)
    if (!absent(&fs, forbidden[i])) return fail(forbidden[i]);
  if (lfs_unmount(&fs)) return fail("unmount");
  if (create) {
    FILE *f=fopen(argv[2], "wb"); if (!f) return fail("create image");
    if (fwrite(disk, 1, SIZE, f) != SIZE) return fail("save image");
    if (fclose(f)) return fail("close image");
  }
  printf("Nine resources verified with firmware LittleFS core; %s.\n",
         markerSize ? "shipping marker factory.pending present" : "no factory marker");
  return 0;
}
