// getest: draws known shapes with the GE and reads the framebuffer back (docs/05-runtime-hle.md §6).
// Our own code; GPL-3.0-or-later like the rest of the repository.
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspgum.h>
#include <pspkernel.h>
#include <stdio.h>
#include <stdlib.h>

PSP_MODULE_INFO("getest", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

static unsigned int __attribute__((aligned(16))) list[262144];
static unsigned int __attribute__((aligned(16))) texture[4 * 4];
// Palette textures: 8x8 texels, the left half one index and the right half another (rows 32 texels wide for 4-bit, 16
// for 8-bit, as the GE wants), with two 32-bit palettes and one 16-bit palette.
static unsigned char __attribute__((aligned(16))) texture_t4[8 * 16];
static unsigned char __attribute__((aligned(16))) texture_t8[8 * 16];
static unsigned int __attribute__((aligned(16))) palette_a[16], palette_b[16];
static unsigned short __attribute__((aligned(16))) palette_565[32];
// What block transfers copy out of 16-bit framebuffers into RAM.
static unsigned short __attribute__((aligned(16))) copied_565[16 * 8], copied_4444[16 * 8];
// What block transfers copy out of framebuffers into RAM in the same list as they are drawn.
static unsigned int __attribute__((aligned(16))) copied_8888[8 * 8];
static unsigned short __attribute__((aligned(16))) copied_5551[8 * 8];
static int passed, failed;

#define VRAM ((volatile unsigned int *)0x44000000)
#define PIXEL(x, y) VRAM[(y) * 512 + (x)]

static void check_pixel(const char *name, int x, int y, unsigned expected, int tolerance) {
    // Alpha holds stencil on the PSP and depends on stencil settings, so only RGB is compared.
    unsigned got = PIXEL(x, y) & 0x00FFFFFFu;
    expected &= 0x00FFFFFFu;
    int ok = 1;
    for (int i = 0; i < 24; i += 8) {
        int a = (got >> i) & 0xFF, b = (expected >> i) & 0xFF;
        if (abs(a - b) > tolerance) ok = 0;
    }
    if (ok) ++passed;
    else { ++failed; printf("FAIL %s at (%d,%d): got %08x expected %08x\n", name, x, y, got, expected); }
}

static void check_value(const char *name, int index, unsigned got, unsigned expected, unsigned mask) {
    if ((got & mask) == (expected & mask)) ++passed;
    else { ++failed; printf("FAIL %s [%d]: got %08x expected %08x\n", name, index, got & mask, expected & mask); }
}

// The scissor, x2 and y2 included, written as the GE's registers (sceGuScissor's own arguments changed meaning across
// SDK versions).
static void scissor(int x1, int y1, int x2, int y2) {
    sceGuSendCommandi(212, (y1 << 10) | x1);
    sceGuSendCommandi(213, (y2 << 10) | x2);
}

struct ColorVertex { unsigned int color; short x, y, z; };
struct TexVertex { short u, v; short x, y, z; };
struct Vertex3D { unsigned int color; float x, y, z; };

int main(void) {
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            texture[y * 4 + x] = ((x ^ y) & 1) ? 0xFFFFFFFFu : 0xFF00FF00u; // white / green checker
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 4; ++x) texture_t4[y * 16 + x / 2] = 0x11; // two 4-bit texels a byte, the first low: index 1
        for (int x = 4; x < 8; x += 2) texture_t4[y * 16 + x / 2] = 0x22; // index 2
        for (int x = 0; x < 8; ++x) texture_t8[y * 16 + x] = x < 4 ? 3 : 5;
    }
    palette_a[1] = 0xFF0000FFu; // red
    palette_a[2] = 0xFF00FF00u; // green
    palette_b[1] = 0xFFFF0000u; // blue
    palette_b[2] = 0xFFFFFF00u; // cyan
    palette_565[3] = 0x001F;    // red: R in the low 5 bits
    palette_565[5] = 0x07E0;    // green: G in the middle 6 bits
    sceKernelDcacheWritebackAll(); // the GE reads them from memory

    sceGuInit();
    sceGuStart(GU_DIRECT, list);
    sceGuDrawBuffer(GU_PSM_8888, (void *)0, 512);
    sceGuDispBuffer(480, 272, (void *)0x88000, 512);
    sceGuDepthBuffer((void *)0x110000, 512);
    sceGuOffset(2048 - 240, 2048 - 136);
    sceGuViewport(2048, 2048, 480, 272);
    sceGuDepthRange(65535, 0);
    sceGuScissor(0, 0, 480, 272);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuFinish();
    sceGuSync(0, 0);
    sceGuDisplay(GU_TRUE);

    sceGuStart(GU_DIRECT, list);
    sceGuClearColor(0xFF402010);
    sceGuClearDepth(0);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);

    // Through-mode sprite.
    struct ColorVertex *s = sceGuGetMemory(2 * sizeof(struct ColorVertex));
    s[0] = (struct ColorVertex){0xFF0000FF, 10, 10, 0};
    s[1] = (struct ColorVertex){0xFF0000FF, 50, 50, 0};
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, s);

    // Through-mode triangle.
    struct ColorVertex *t = sceGuGetMemory(3 * sizeof(struct ColorVertex));
    t[0] = (struct ColorVertex){0xFF00FF00, 60, 10, 0};
    t[1] = (struct ColorVertex){0xFF00FF00, 120, 10, 0};
    t[2] = (struct ColorVertex){0xFF00FF00, 60, 70, 0};
    sceGuDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 3, 0, t);

    // Textured sprite: 4x4 checker stretched to 64x64.
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexImage(0, 4, 4, 4, texture);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    struct TexVertex *tv = sceGuGetMemory(2 * sizeof(struct TexVertex));
    tv[0] = (struct TexVertex){0, 0, 140, 10, 0};
    tv[1] = (struct TexVertex){4, 4, 204, 74, 0};
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, tv);
    sceGuDisable(GU_TEXTURE_2D);

    // Alpha blending: half-transparent white over the red sprite.
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    struct ColorVertex *b = sceGuGetMemory(2 * sizeof(struct ColorVertex));
    b[0] = (struct ColorVertex){0x80FFFFFF, 30, 30, 0};
    b[1] = (struct ColorVertex){0x80FFFFFF, 50, 50, 0};
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, b);
    sceGuDisable(GU_BLEND);

    // Palette textures (CLUT): one 4-bit texture drawn with two palettes in the same frame, then an 8-bit one with a
    // 16-bit palette; 8x8 texels stretched to 16x16.
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    sceGuTexMode(GU_PSM_T4, 0, 0, 0);
    sceGuTexImage(0, 8, 8, 32, texture_t4);
    sceGuClutMode(GU_PSM_8888, 0, 0xFF, 0);
    sceGuClutLoad(2, palette_a);
    struct TexVertex *ca = sceGuGetMemory(2 * sizeof(struct TexVertex));
    ca[0] = (struct TexVertex){0, 0, 10, 230, 0};
    ca[1] = (struct TexVertex){8, 8, 26, 246, 0};
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, ca);
    sceGuClutLoad(2, palette_b);
    struct TexVertex *cb = sceGuGetMemory(2 * sizeof(struct TexVertex));
    cb[0] = (struct TexVertex){0, 0, 30, 230, 0};
    cb[1] = (struct TexVertex){8, 8, 46, 246, 0};
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, cb);
    sceGuTexMode(GU_PSM_T8, 0, 0, 0);
    sceGuTexImage(0, 8, 8, 16, texture_t8);
    sceGuClutMode(GU_PSM_5650, 0, 0xFF, 0);
    sceGuClutLoad(2, palette_565);
    struct TexVertex *c8 = sceGuGetMemory(2 * sizeof(struct TexVertex));
    c8[0] = (struct TexVertex){0, 0, 50, 230, 0};
    c8[1] = (struct TexVertex){8, 8, 66, 246, 0};
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, c8);
    sceGuDisable(GU_TEXTURE_2D);

    // 16-bit framebuffers off screen (565 at 0x160000, 4444 at 0x164000, 64 pixels a row): red on the left, green on
    // the right, read back below with block transfers into RAM.
    static const int psm16[2] = {GU_PSM_5650, GU_PSM_4444};
    for (int i = 0; i < 2; ++i) {
        sceGuDrawBufferList(psm16[i], (void *)(0x160000 + i * 0x4000), 64);
        scissor(0, 0, 63, 15);
        struct ColorVertex *q = sceGuGetMemory(4 * sizeof(struct ColorVertex));
        q[0] = (struct ColorVertex){0xFF0000FF, 0, 0, 0};
        q[1] = (struct ColorVertex){0xFF0000FF, 8, 8, 0};
        q[2] = (struct ColorVertex){0xFF00FF00, 8, 0, 0};
        q[3] = (struct ColorVertex){0xFF00FF00, 16, 8, 0};
        sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 4, 0, q);
    }
    sceGuDrawBufferList(GU_PSM_8888, (void *)0, 512);
    scissor(0, 0, 479, 271);

    // Depth (through mode, z as given; the depth buffer was cleared to 0): yellow at z 0x8000, then magenta at z 0x4000
    // over its right half and on past it, then white at z 0xC000 in the middle, all with GEQUAL: the magenta loses where
    // the yellow is and wins past it, the white wins.
    sceGuEnable(GU_DEPTH_TEST);
    sceGuDepthFunc(GU_GEQUAL);
    sceGuDepthMask(GU_FALSE); // GU_FALSE: depth is written
    struct ColorVertex *d = sceGuGetMemory(6 * sizeof(struct ColorVertex));
    d[0] = (struct ColorVertex){0xFF00FFFF, 100, 230, 0x8000};
    d[1] = (struct ColorVertex){0xFF00FFFF, 140, 260, 0x8000};
    d[2] = (struct ColorVertex){0xFFFF00FF, 120, 230, 0x4000};
    d[3] = (struct ColorVertex){0xFFFF00FF, 160, 260, 0x4000};
    d[4] = (struct ColorVertex){0xFFFFFFFF, 128, 230, 0xC000};
    d[5] = (struct ColorVertex){0xFFFFFFFF, 136, 260, 0xC000};
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 6, 0, d);
    sceGuDisable(GU_DEPTH_TEST);

    // Alpha test GREATER 0x80: a sprite with alpha 0x40 is not drawn, one with 0xC0 is (without blending).
    sceGuEnable(GU_ALPHA_TEST);
    sceGuAlphaFunc(GU_GREATER, 0x80, 0xFF);
    struct ColorVertex *at = sceGuGetMemory(4 * sizeof(struct ColorVertex));
    at[0] = (struct ColorVertex){0x40FFFFFF, 170, 230, 0};
    at[1] = (struct ColorVertex){0x40FFFFFF, 190, 250, 0};
    at[2] = (struct ColorVertex){0xC0FFFF00, 200, 230, 0};
    at[3] = (struct ColorVertex){0xC0FFFF00, 220, 250, 0};
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 4, 0, at);
    sceGuDisable(GU_ALPHA_TEST);

    // Scissor x 300..319, y 230..249 (both ends included) around a larger gray sprite.
    scissor(300, 230, 319, 249);
    struct ColorVertex *sc = sceGuGetMemory(2 * sizeof(struct ColorVertex));
    sc[0] = (struct ColorVertex){0xFF808080, 290, 225, 0};
    sc[1] = (struct ColorVertex){0xFF808080, 330, 260, 0};
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, sc);
    scissor(0, 0, 479, 271);

    // Render to texture: four 8x8 squares drawn into a framebuffer off screen (8888 at 0x170000, 64 pixels a row), which
    // is then the texture of a sprite on screen, each texel 2x2 pixels.
    sceGuDrawBufferList(GU_PSM_8888, (void *)0x170000, 64);
    scissor(0, 0, 63, 15);
    struct ColorVertex *r = sceGuGetMemory(8 * sizeof(struct ColorVertex));
    r[0] = (struct ColorVertex){0xFF0000FF, 0, 0, 0};
    r[1] = (struct ColorVertex){0xFF0000FF, 8, 8, 0};
    r[2] = (struct ColorVertex){0xFF00FF00, 8, 0, 0};
    r[3] = (struct ColorVertex){0xFF00FF00, 16, 8, 0};
    r[4] = (struct ColorVertex){0xFFFF0000, 0, 8, 0};
    r[5] = (struct ColorVertex){0xFFFF0000, 8, 16, 0};
    r[6] = (struct ColorVertex){0xFFFFFFFF, 8, 8, 0};
    r[7] = (struct ColorVertex){0xFFFFFFFF, 16, 16, 0};
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 8, 0, r);
    sceGuDrawBufferList(GU_PSM_8888, (void *)0, 512);
    scissor(0, 0, 479, 271);
    sceGuTexFlush();
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexImage(0, 16, 16, 64, (void *)0x04170000);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    struct TexVertex *rt = sceGuGetMemory(2 * sizeof(struct TexVertex));
    rt[0] = (struct TexVertex){0, 0, 360, 230, 0};
    rt[1] = (struct TexVertex){16, 16, 392, 262, 0};
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, rt);
    sceGuDisable(GU_TEXTURE_2D);

    // Block transfers into RAM in the same list as the drawing they copy (a renderer that keeps the picture on the GPU
    // must bring it back for them): the red sprite at (10,10) in 8888, and blue drawn into a 5551 framebuffer off screen
    // (0x168000, 64 pixels a row).
    sceGuCopyImage(GU_PSM_8888, 10, 10, 8, 8, 512, (void *)0x44000000, 0, 0, 8, copied_8888);
    sceGuTexSync();
    sceGuDrawBufferList(GU_PSM_5551, (void *)0x168000, 64);
    scissor(0, 0, 63, 15);
    struct ColorVertex *b5 = sceGuGetMemory(2 * sizeof(struct ColorVertex));
    b5[0] = (struct ColorVertex){0xFFFF0000, 0, 0, 0};
    b5[1] = (struct ColorVertex){0xFFFF0000, 8, 8, 0};
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, b5);
    sceGuCopyImage(GU_PSM_5551, 0, 0, 8, 8, 64, (void *)0x44168000, 0, 0, 8, copied_5551);
    sceGuTexSync();
    sceGuDrawBufferList(GU_PSM_8888, (void *)0, 512);
    scissor(0, 0, 479, 271);

    // A transformed, perspective-projected triangle in front of the camera, centered on screen.
    sceGumMatrixMode(GU_PROJECTION);
    sceGumLoadIdentity();
    sceGumPerspective(75.0f, 16.0f / 9.0f, 0.5f, 1000.0f);
    sceGumMatrixMode(GU_VIEW);
    sceGumLoadIdentity();
    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();
    struct Vertex3D *v = sceGuGetMemory(3 * sizeof(struct Vertex3D));
    v[0] = (struct Vertex3D){0xFFFF0000, -1.0f, -1.0f, -3.0f};
    v[1] = (struct Vertex3D){0xFFFF0000, 1.0f, -1.0f, -3.0f};
    v[2] = (struct Vertex3D){0xFFFF0000, 0.0f, 1.0f, -3.0f};
    sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 3, 0, v);

    // Block transfer: copy the red sprite area to (400,200).
    sceGuCopyImage(GU_PSM_8888, 10, 10, 16, 16, 512, (void *)0x44000000, 400, 200, 512, (void *)0x44000000);
    sceGuTexSync();

    sceGuFinish();
    sceGuSync(0, 0);

    // The 16-bit framebuffers into RAM, in a list of their own.
    sceGuStart(GU_DIRECT, list);
    sceGuCopyImage(GU_PSM_5650, 0, 0, 16, 8, 64, (void *)0x44160000, 0, 0, 16, copied_565);
    sceGuTexSync();
    sceGuCopyImage(GU_PSM_4444, 0, 0, 16, 8, 64, (void *)0x44164000, 0, 0, 16, copied_4444);
    sceGuTexSync();
    sceGuFinish();
    sceGuSync(0, 0);
    sceKernelDcacheWritebackInvalidateAll();

    // The framebuffer drawn to is shown before its pixels are read: a renderer that keeps the picture on the GPU copies
    // the picture shown back into it, as games that read the screen need, a few frames later. Shown until its last
    // pixel (the clear color) is there, at most 300 frames.
    for (int i = 0; i < 300 && (i < 8 || (PIXEL(479, 271) & 0x00FFFFFFu) == 0); ++i) {
        sceDisplaySetFrameBuf((void *)0x44000000, 512, PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_NEXTFRAME);
        sceDisplayWaitVblankStart();
    }

    check_pixel("clear color", 300, 150, 0xFF402010, 0);
    check_pixel("sprite", 20, 20, 0xFF0000FF, 0);
    check_pixel("sprite edge excluded", 50, 20, 0xFF402010, 0);
    check_pixel("triangle inside", 70, 20, 0xFF00FF00, 0);
    check_pixel("triangle outside", 115, 60, 0xFF402010, 0);
    check_pixel("texture texel 0,0", 145, 15, 0xFF00FF00, 0);
    check_pixel("texture texel 1,0", 161, 15, 0xFFFFFFFF, 0);
    check_pixel("texture texel 1,1", 161, 31, 0xFF00FF00, 0);
    check_pixel("alpha blend", 40, 40, 0xFF8080FF, 2);
    check_pixel("3d triangle center", 240, 140, 0xFFFF0000, 0);
    check_pixel("3d triangle outside", 240, 30, 0xFF402010, 0);
    check_pixel("block transfer", 405, 205, 0xFF0000FF, 0);
    check_pixel("palette 4-bit", 14, 238, 0xFF0000FF, 0);
    check_pixel("palette 4-bit index 2", 22, 238, 0xFF00FF00, 0);
    check_pixel("palette loaded again", 34, 238, 0xFFFF0000, 0);
    check_pixel("palette loaded again index 2", 42, 238, 0xFFFFFF00, 0);
    check_pixel("palette 8-bit 565", 54, 238, 0xFF0000FF, 0);
    check_pixel("palette 8-bit 565 index 5", 62, 238, 0xFF00FF00, 0);
    check_pixel("depth test fails", 124, 245, 0xFF00FFFF, 0);
    check_pixel("depth test passes", 150, 245, 0xFFFF00FF, 0);
    check_pixel("depth test nearer", 132, 245, 0xFFFFFFFF, 0);
    check_pixel("alpha test fails", 180, 240, 0xFF402010, 0);
    check_pixel("alpha test passes", 210, 240, 0xFFFFFF00, 0);
    check_pixel("scissor inside", 310, 240, 0xFF808080, 0);
    check_pixel("scissor last column", 319, 240, 0xFF808080, 0);
    check_pixel("scissor last row", 310, 249, 0xFF808080, 0);
    check_pixel("scissor right", 320, 240, 0xFF402010, 0);
    check_pixel("scissor left", 299, 240, 0xFF402010, 0);
    check_pixel("scissor below", 310, 250, 0xFF402010, 0);
    check_pixel("render to texture", 364, 234, 0xFF0000FF, 0);
    check_pixel("render to texture 1,0", 380, 234, 0xFF00FF00, 0);
    check_pixel("render to texture 0,1", 364, 250, 0xFFFF0000, 0);
    check_pixel("render to texture 1,1", 380, 250, 0xFFFFFFFF, 0);
    check_value("copy to RAM 8888", 3 * 8 + 3, copied_8888[3 * 8 + 3], 0xFF0000FF, 0x00FFFFFF);
    check_value("copy to RAM 5551", 3 * 8 + 3, copied_5551[3 * 8 + 3], 0x7C00, 0x7FFF); // B in bits 10-14
    // 565: R in bits 0-4, G 5-10, B 11-15. 4444: R G B A a nibble each from the bottom; A (stencil) is not compared.
    check_value("framebuffer 565", 3 * 16 + 3, copied_565[3 * 16 + 3], 0x001F, 0xFFFF);
    check_value("framebuffer 565", 3 * 16 + 12, copied_565[3 * 16 + 12], 0x07E0, 0xFFFF);
    check_value("framebuffer 4444", 3 * 16 + 3, copied_4444[3 * 16 + 3], 0x000F, 0x0FFF);
    check_value("framebuffer 4444", 3 * 16 + 12, copied_4444[3 * 16 + 12], 0x00F0, 0x0FFF);

    printf("getest: %d passed, %d failed\n", passed, failed);
    sceKernelExitGame();
    return 0;
}
