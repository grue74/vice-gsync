#import "metal_renderer.h"
#import <AppKit/AppKit.h>
#import <OpenGL/OpenGL.h>
#import <OpenGL/gl3.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static GLuint shader(GLenum type, NSString *path)
{
    NSString *source = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil];
    assert(source);
    const char *text = source.UTF8String;
    GLuint object = glCreateShader(type);
    glShaderSource(object, 1, &text, NULL);
    glCompileShader(object);
    GLint success;
    glGetShaderiv(object, GL_COMPILE_STATUS, &success);
    if (!success) {
        char log[4096];
        glGetShaderInfoLog(object, sizeof(log), NULL, log);
        fprintf(stderr, "%s: %s\n", path.UTF8String, log);
        abort();
    }
    return object;
}

static GLuint program(NSString *directory, const char *entry, BOOL reference)
{
    GLuint vertex = shader(GL_VERTEX_SHADER, [directory stringByAppendingPathComponent:
        reference ? @"crt_vertex_source.glsl" : @"generated/vs_main.glsl"]);
    NSString *filename = reference ? [NSString stringWithFormat:@"crt_%s_source.glsl",
        strcmp(entry, "ps_afterglow") == 0 ? "afterglow" : strcmp(entry, "ps_screen") == 0 ? "screen" : "glow"] :
        [NSString stringWithFormat:@"generated/%s.glsl", entry];
    GLuint fragment = shader(GL_FRAGMENT_SHADER, [directory stringByAppendingPathComponent:
        filename]);
    GLuint result = glCreateProgram();
    glAttachShader(result, vertex);
    glAttachShader(result, fragment);
    glLinkProgram(result);
    GLint success;
    glGetProgramiv(result, GL_LINK_STATUS, &success);
    assert(success);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    if (!reference) glUniformBlockBinding(result, glGetUniformBlockIndex(result, "params"), 0);
    return result;
}

static void draw(GLuint program, GLuint output, int width, int height, GLuint textures[4], crt_shader_constants_t p)
{
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, output, 0);
    assert(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, width, height);
    glUseProgram(program);
    const char *names[] = {"frame0", "frame1", "history", "glow"};
    for (int i = 0; i < 4; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        char name[128];
        snprintf(name, sizeof(name), "SPIRV_Cross_Combined%sSPIRV_Cross_DummySampler", names[i]);
        glUniform1i(glGetUniformLocation(program, name), i);
        glUniform1i(glGetUniformLocation(program, names[i]), i);
    }
    glUniform1i(glGetUniformLocation(program, "SPIRV_Cross_CombinedparamSPIRV_Cross_DummySampler"), textures[2] ? 2 : 3);
    glUniform1i(glGetUniformLocation(program, "src"), textures[2] ? 2 : 3);
    glUniform2f(glGetUniformLocation(program, "dir"), textures[2] ? 1 : 0, textures[2] ? 0 : 1);
    glUniform4fv(glGetUniformLocation(program, "rect"), 1, p.rect);
    glUniform4fv(glGetUniformLocation(program, "bg"), 1, p.bg);
    glUniform2fv(glGetUniformLocation(program, "frame"), 1, p.frame);
    glUniform2fv(glGetUniformLocation(program, "flip"), 1, p.flip);
    glUniform3f(glGetUniformLocation(program, "decay"), p.decay, p.decay_g, p.decay_b);
    glUniform3fv(glGetUniformLocation(program, "tint"), 1, p.tint);
#define SET_FLOAT(name) glUniform1f(glGetUniformLocation(program, #name), p.name)
    SET_FLOAT(gamma); SET_FLOAT(interlaced); SET_FLOAT(mono); SET_FLOAT(view_height);
    SET_FLOAT(curvature); SET_FLOAT(corner); SET_FLOAT(scanlines); SET_FLOAT(sharpness);
    SET_FLOAT(beam_dark); SET_FLOAT(beam_bright); SET_FLOAT(mask_type); SET_FLOAT(mask_size);
    SET_FLOAT(mask_dark); SET_FLOAT(mask_light); SET_FLOAT(mask_spill); SET_FLOAT(halation);
    SET_FLOAT(vignette); SET_FLOAT(convergence);
#undef SET_FLOAT
    glDrawArrays(GL_TRIANGLES, 0, 3);
    assert(glGetError() == GL_NO_ERROR);
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        if (argc == 3 && strcmp(argv[1], "--library-only") == 0) {
            NSError *error = nil;
            id<MTLDevice> device = MTLCreateSystemDefaultDevice();
            ViceMetalRenderer *renderer = [[ViceMetalRenderer alloc] initWithDevice:device
                shaderPath:@(argv[2]) error:&error];
            if (!renderer) {
                NSLog(@"Packaged Metal library failed to load: %@", error);
                [device release];
                return 1;
            }
            [renderer release];
            [device release];
            puts("Packaged Metal library: nearest and all CRT pipelines loaded");
            return 0;
        }
        assert(argc == 2 || argc == 3);
        NSError *error = nil;
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        const char *prebuilt = getenv("VICE_CRT_PREBUILT");
        ViceMetalRenderer *renderer = [[ViceMetalRenderer alloc] initWithDevice:device
            shaderPath:prebuilt ? @(prebuilt) : [@(argv[1]) stringByAppendingPathComponent:@"nearest.metal"] error:&error];
        assert(renderer);
        if (!prebuilt) assert([renderer loadCRTFromDirectory:@(argv[1]) error:&error]);
        CGLPixelFormatAttribute attributes[] = {kCGLPFAOpenGLProfile,
            (CGLPixelFormatAttribute)kCGLOGLPVersion_3_2_Core, kCGLPFAAllowOfflineRenderers, 0};
        CGLPixelFormatObj format;
        GLint count;
        CGLContextObj context;
        assert(CGLChoosePixelFormat(attributes, &format, &count) == kCGLNoError);
        assert(CGLCreateContext(format, NULL, &context) == kCGLNoError);
        CGLDestroyPixelFormat(format);
        assert(CGLSetCurrentContext(context) == kCGLNoError);
        NSString *glDirectory = @(argv[argc == 3 ? 2 : 1]);
        GLuint programs[] = {program(glDirectory, "ps_afterglow", argc == 3), program(glDirectory, "ps_glow_h", argc == 3),
            program(glDirectory, "ps_glow_v", argc == 3), program(glDirectory, "ps_screen", argc == 3)};
        GLuint vao, fbo, ubo, textures[7];
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glGenBuffers(1, &ubo);
        glBindBuffer(GL_UNIFORM_BUFFER, ubo);
        glBindBufferBase(GL_UNIFORM_BUFFER, 0, ubo);
        glGenTextures(7, textures);
        enum { W = 64, H = 48, OW = 213, OH = 157 };
        unsigned char pixels[W * H * 4], previous[sizeof(pixels)];
        unsigned char actual[OW * OH * 4], expected[sizeof(actual)], shown[sizeof(actual)];
        memset(previous, 0, sizeof(previous));
        const char *fixture = getenv("VICE_CRT_FIXTURE");
        NSBitmapImageRep *real = fixture ? [NSBitmapImageRep imageRepWithData:[NSData dataWithContentsOfFile:@(fixture)]] : nil;
        assert(!fixture || (real.pixelsWide == W && real.pixelsHigh == H && real.bitsPerSample == 8 && !real.planar));
        for (int i = 0; i < 7; i++) {
            glBindTexture(GL_TEXTURE_2D, textures[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, i < 2 || i == 6 ? GL_RGBA8 : GL_RGBA16F,
                i == 6 ? OW : W, i == 6 ? OH : H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[i], 0);
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        id<MTLTexture> output = [renderer offscreenWidth:OW height:OH];
        int current = 0;
        for (int step = 0; step < 8; step++) {
            for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
                int p = (y * W + x) * 4;
                if (real) {
                    memcpy(pixels + p, real.bitmapData + y * real.bytesPerRow + (x + step * 2) % W * real.samplesPerPixel, 3);
                } else {
                    pixels[p] = (x * 17 + y * 3) % 256 / (step & 1 ? 4 : 1);
                    pixels[p + 1] = (x * 5 + y * 11) % 256 / (step & 1 ? 3 : 1);
                    pixels[p + 2] = (x * 13 + y * 7) % 256 / (step & 1 ? 2 : 1);
                }
                pixels[p + 3] = step > 5 && y % 2 ? 0 : 255;
            }
            crt_shader_constants_t constants = {
                .rect = {7, 5, OW - 9, OH - 6}, .bg = {0.2, 0.2, 0.2, 1},
                .frame = {W, H}, .flip = {step & 1, (step >> 1) & 1},
                .decay = 0.75, .decay_g = 0.6, .decay_b = 0.4, .gamma = 2.2,
                .interlaced = step > 5, .curvature = 0.025, .corner = 0.04,
                .scanlines = 0.8, .sharpness = 1.5, .beam_dark = 0.25, .beam_bright = 0.49,
                .mask_type = step % 4, .mask_size = step & 1 ? 3 : 4,
                .mask_dark = 0.4, .mask_light = 1.8, .mask_spill = 0.3,
                .halation = 0.2, .vignette = 0.6, .convergence = 0.4,
                .mono = step == 4, .tint = {0.7, 1, 0.6}, .view_height = OH
            };
            ViceMetalFrame frame = {.pixels = pixels, .width = W, .height = H,
                .sequence = step + 1, .field = step & 1, .crt = 1, .shader = constants};
            ViceMetalSubmission *submission = [renderer drawFrame:frame texture:output drawable:nil target:0];
            assert(submission.commandSucceeded);
            [output getBytes:actual bytesPerRow:OW * 4 fromRegion:MTLRegionMake2D(0, 0, OW, OH) mipmapLevel:0];
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, textures[0]);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            glBindTexture(GL_TEXTURE_2D, textures[1]);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, step ? previous : pixels);
            glBufferData(GL_UNIFORM_BUFFER, sizeof(constants), &constants, GL_STREAM_DRAW);
            int next = current ^ 1;
            draw(programs[0], textures[2 + next], W, H,
                (GLuint[]){textures[0], textures[1], textures[2 + current], 0}, constants);
            current = next;
            draw(programs[1], textures[4], W, H, (GLuint[]){0, 0, textures[2 + current], 0}, constants);
            draw(programs[2], textures[5], W, H, (GLuint[]){0, 0, 0, textures[4]}, constants);
            draw(programs[3], textures[6], OW, OH, (GLuint[]){0, 0, textures[2 + current], textures[5]}, constants);
            glReadPixels(0, 0, OW, OH, GL_RGBA, GL_UNSIGNED_BYTE, expected);
            unsigned int maximum = 0;
            unsigned long long sum = 0;
            unsigned int lit = 0;
            for (int y = 0; y < OH; y++) for (int x = 0; x < OW * 4; x++) {
                unsigned int delta = abs(actual[y * OW * 4 + x] - expected[(OH - 1 - y) * OW * 4 + x]);
                if (delta > maximum) maximum = delta;
                sum += delta;
                if (x % 4 != 3 && actual[y * OW * 4 + x] > 64) lit++;
            }
            unsigned int moved = 0;
            for (unsigned int i = 0; step && i < sizeof(actual); i++) moved += i % 4 != 3 && actual[i] != shown[i];
            printf("CRT frame %d: max=%u mean=%.6f /255, lit=%u, changed from previous frame=%u\n",
                step, maximum, (double)sum / sizeof(actual), lit, moved);
            assert(maximum <= 3 && (double)sum / sizeof(actual) <= 0.25);
            assert(lit > OW * OH / 4);
            assert(step == 0 || moved > OW * OH / 4);
            memcpy(shown, actual, sizeof(shown));
            submission = [renderer drawFrame:frame texture:output drawable:nil target:0];
            assert(submission.commandSucceeded);
            unsigned char repeated[sizeof(actual)];
            [output getBytes:repeated bytesPerRow:OW * 4 fromRegion:MTLRegionMake2D(0, 0, OW, OH) mipmapLevel:0];
            assert(memcmp(repeated, actual, sizeof(actual)) == 0);
            memcpy(previous, pixels, sizeof(previous));
        }
        ViceMetalFrame off = {.pixels = pixels, .width = W, .height = H, .scaleX = 1, .scaleY = 1};
        assert([renderer drawFrame:off texture:output drawable:nil target:0].commandSucceeded);
        [output getBytes:expected bytesPerRow:OW * 4 fromRegion:MTLRegionMake2D(0, 0, OW, OH) mipmapLevel:0];
        unsigned int changed = 0, maximum = 0;
        for (unsigned int i = 0; i < sizeof(actual); i++) {
            if (i % 4 == 3) continue;
            unsigned int delta = abs(actual[i] - expected[i]);
            if (delta > maximum) maximum = delta;
            if (delta > 3) changed++;
        }
        printf("CRT versus shader-off: max=%u, changed RGB bytes=%u/%u\n", maximum, changed, OW * OH * 3);
        assert(maximum > 3 && changed > OW * OH / 4);
        glDeleteTextures(7, textures);
        glDeleteBuffers(1, &ubo);
        glDeleteFramebuffers(1, &fbo);
        glDeleteVertexArrays(1, &vao);
        for (int i = 0; i < 4; i++) glDeleteProgram(programs[i]);
        CGLSetCurrentContext(NULL);
        CGLDestroyContext(context);
        [renderer release];
        [device release];
    }
    return 0;
}
