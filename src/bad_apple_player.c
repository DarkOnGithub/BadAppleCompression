#include <tice.h>
#include <graphx.h>
#include <keypadc.h>
#include <fileioc.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <debug.h>
#include <time.h>
#include <sys/timers.h>


#define OUTPUT_WIDTH 280
#define OUTPUT_HEIGHT 200
#define BLOCK_SIZE 5
#define PATTERN_COUNT 64
#define BITS_PER_PATTERN_INDEX 7
#define BLOCKS_PER_ROW (OUTPUT_WIDTH / BLOCK_SIZE)
#define BLOCKS_PER_COL (OUTPUT_HEIGHT / BLOCK_SIZE)
#define TOTAL_BLOCKS (BLOCKS_PER_ROW * BLOCKS_PER_COL)
#define SCREEN_OFFSET_X ((LCD_WIDTH - OUTPUT_WIDTH) / 2)
#define SCREEN_OFFSET_Y ((LCD_HEIGHT - OUTPUT_HEIGHT) / 2)
#define APP_VAR_PREFIX "BA"
#define MAX_APPVARS 60
#define CHUNK_BUFFER_SIZE 16384
#define PATTERN_UNPACK_BUFFER_SIZE 4096
#define TARGET_FPS 15
#define FRAME_TIME_MS (1000 / TARGET_FPS)

 typedef struct {
     uint16_t pattern_count;
     uint32_t frame_count;
     bool uses_temporal_delta;
     uint8_t num_appvars;
     uint32_t total_data_size;
     uint32_t global_offset;
     uint8_t current_appvar_idx;
     ti_var_t current_file;
     uint32_t appvar_sizes[MAX_APPVARS];
     uint32_t appvar_offsets[MAX_APPVARS];
} video_header_t;

static video_header_t video_header;
static uint32_t pattern_dictionary[PATTERN_COUNT] __attribute__((aligned(4)));
static uint8_t frame_buffer[TOTAL_BLOCKS] __attribute__((aligned(4)));
static uint8_t previous_frame[TOTAL_BLOCKS] __attribute__((aligned(4)));
static uint8_t two_frames_ago[TOTAL_BLOCKS] __attribute__((aligned(4)));
static uint16_t screen_positions_x[TOTAL_BLOCKS] __attribute__((aligned(4)));
static uint16_t screen_positions_y[TOTAL_BLOCKS] __attribute__((aligned(4)));
static uint8_t chunk_buffer[CHUNK_BUFFER_SIZE] __attribute__((aligned(4)));
static uint8_t unpack_buffer[PATTERN_UNPACK_BUFFER_SIZE] __attribute__((aligned(4)));

static uint8_t bit_unpack_lut_7bit[256][2] __attribute__((aligned(4)));
static bool lut_initialized = false;


static gfx_sprite_t* pattern_sprites[PATTERN_COUNT] __attribute__((aligned(4)));
static gfx_sprite_t* temp_pattern_sprite __attribute__((aligned(4)));
static bool allocate_memory(void) __attribute__((hot, flatten));
static void free_memory(void);
static bool load_video_header(void) __attribute__((cold));
static bool read_data_bytes(void *dest, uint32_t size) __attribute__((hot, always_inline));
static bool load_next_frame(void) __attribute__((hot, always_inline));
static void render_frame(void) __attribute__((hot, always_inline, flatten));
static void precompute_screen_positions(void) __attribute__((cold));
static bool unpack_pattern_indices_streaming(uint32_t packed_size, uint8_t *output, uint16_t count) __attribute__((hot, always_inline));
static bool pre_render_pattern_sprites(void) __attribute__((cold));
static void render_pattern_sprite(uint8_t pattern_index, uint16_t x, uint16_t y) __attribute__((hot, always_inline, flatten));
static void init_vectorized_unpacking_lut(void) __attribute__((cold));
static bool unpack_pattern_indices_vectorized(uint32_t packed_size, uint8_t *output, uint16_t count) __attribute__((hot, always_inline));
static bool allocate_memory(void) {
    temp_pattern_sprite = gfx_MallocSprite(BLOCK_SIZE, BLOCK_SIZE);
    if (!temp_pattern_sprite) return false;
    return true;
}
static void free_memory(void) {
    for (uint16_t i = 0; i < PATTERN_COUNT; i++) {
        if (pattern_sprites[i]) {
            free(pattern_sprites[i]);
            pattern_sprites[i] = NULL;
        }
    }
    if (temp_pattern_sprite) {
        free(temp_pattern_sprite);
        temp_pattern_sprite = NULL;
    }
}
 bool init_video_player(void) {
    if (!allocate_memory()) {
        free_memory();
        return false;
    }
    
    gfx_Begin();
    gfx_SetDrawBuffer();
    
    precompute_screen_positions();
    init_vectorized_unpacking_lut();
    memset(&video_header, 0, sizeof(video_header_t));
    video_header.current_appvar_idx = 255;
    video_header.current_file = 0;
    
    memset(previous_frame, 0xFF, TOTAL_BLOCKS);
    memset(two_frames_ago, 0xFF, TOTAL_BLOCKS);
    memset(frame_buffer, 0, TOTAL_BLOCKS);
    
    return true;
}

static void precompute_screen_positions(void) {
    uint16_t block_index = 0;
    
    #pragma GCC unroll 8
    for (; block_index + 7 < TOTAL_BLOCKS; block_index += 8) {
        uint16_t block_row, block_col;
        
        block_row = block_index / BLOCKS_PER_ROW;
         block_col = block_index % BLOCKS_PER_ROW;
         screen_positions_x[block_index] = SCREEN_OFFSET_X + (block_col * BLOCK_SIZE);
        screen_positions_y[block_index] = SCREEN_OFFSET_Y + (block_row * BLOCK_SIZE);
        
        block_row = (block_index + 1) / BLOCKS_PER_ROW;
         block_col = (block_index + 1) % BLOCKS_PER_ROW;
         screen_positions_x[block_index + 1] = SCREEN_OFFSET_X + (block_col * BLOCK_SIZE);
        screen_positions_y[block_index + 1] = SCREEN_OFFSET_Y + (block_row * BLOCK_SIZE);
        
        block_row = (block_index + 2) / BLOCKS_PER_ROW;
         block_col = (block_index + 2) % BLOCKS_PER_ROW;
         screen_positions_x[block_index + 2] = SCREEN_OFFSET_X + (block_col * BLOCK_SIZE);
        screen_positions_y[block_index + 2] = SCREEN_OFFSET_Y + (block_row * BLOCK_SIZE);
        
        block_row = (block_index + 3) / BLOCKS_PER_ROW;
         block_col = (block_index + 3) % BLOCKS_PER_ROW;
         screen_positions_x[block_index + 3] = SCREEN_OFFSET_X + (block_col * BLOCK_SIZE);
        screen_positions_y[block_index + 3] = SCREEN_OFFSET_Y + (block_row * BLOCK_SIZE);
        
        block_row = (block_index + 4) / BLOCKS_PER_ROW;
         block_col = (block_index + 4) % BLOCKS_PER_ROW;
         screen_positions_x[block_index + 4] = SCREEN_OFFSET_X + (block_col * BLOCK_SIZE);
        screen_positions_y[block_index + 4] = SCREEN_OFFSET_Y + (block_row * BLOCK_SIZE);
        
        block_row = (block_index + 5) / BLOCKS_PER_ROW;
         block_col = (block_index + 5) % BLOCKS_PER_ROW;
         screen_positions_x[block_index + 5] = SCREEN_OFFSET_X + (block_col * BLOCK_SIZE);
        screen_positions_y[block_index + 5] = SCREEN_OFFSET_Y + (block_row * BLOCK_SIZE);
        
        block_row = (block_index + 6) / BLOCKS_PER_ROW;
         block_col = (block_index + 6) % BLOCKS_PER_ROW;
         screen_positions_x[block_index + 6] = SCREEN_OFFSET_X + (block_col * BLOCK_SIZE);
        screen_positions_y[block_index + 6] = SCREEN_OFFSET_Y + (block_row * BLOCK_SIZE);
        
        block_row = (block_index + 7) / BLOCKS_PER_ROW;
         block_col = (block_index + 7) % BLOCKS_PER_ROW;
         screen_positions_x[block_index + 7] = SCREEN_OFFSET_X + (block_col * BLOCK_SIZE);
        screen_positions_y[block_index + 7] = SCREEN_OFFSET_Y + (block_row * BLOCK_SIZE);
    }
    
    #pragma GCC unroll 4
    for (; block_index < TOTAL_BLOCKS; block_index++) {
        uint16_t block_row = block_index / BLOCKS_PER_ROW;
        uint16_t block_col = block_index % BLOCKS_PER_ROW;
        screen_positions_x[block_index] = SCREEN_OFFSET_X + (block_col * BLOCK_SIZE);
        screen_positions_y[block_index] = SCREEN_OFFSET_Y + (block_row * BLOCK_SIZE);
    }
}

static bool load_video_header(void) {
    char appvar_name[16];
    
    video_header.num_appvars = 0;
    video_header.total_data_size = 0;
    
    for (uint8_t appvar_index = 0; appvar_index < MAX_APPVARS; appvar_index++) {
        sprintf(appvar_name, "%s%u", APP_VAR_PREFIX, appvar_index);
        
        ti_var_t file = ti_Open(appvar_name, "r");
        if (!file) break;
        
        uint32_t chunk_size;
        if (ti_Read(&chunk_size, sizeof(uint32_t), 1, file) != 1) {
            ti_Close(file);
            break;
        }
        
        video_header.appvar_sizes[appvar_index] = chunk_size;
        video_header.appvar_offsets[appvar_index] = video_header.total_data_size;
        video_header.total_data_size += chunk_size;
        video_header.num_appvars++;
        
        ti_Close(file);
    }
    
    if (video_header.num_appvars == 0) return false;
    
    video_header.global_offset = 0;
    
    if (!read_data_bytes(&video_header.pattern_count, 2)) return false;
    if (video_header.pattern_count > PATTERN_COUNT) return false;
    
    for (uint16_t i = 0; i < video_header.pattern_count; i++) {
        if (!read_data_bytes(&pattern_dictionary[i], 4)) return false;
    }
    
    if (!read_data_bytes(&video_header.frame_count, 4)) return false;
    
    uint8_t temporal_flag;
    if (!read_data_bytes(&temporal_flag, 1)) return false;
    video_header.uses_temporal_delta = (temporal_flag != 0);
    
    return true;
}

static bool open_appvar_file(uint8_t appvar_idx) {
     if (appvar_idx >= video_header.num_appvars) return false;
 
     if (video_header.current_file) {
         ti_Close(video_header.current_file);
         video_header.current_file = 0;
     }
 
     char appvar_name[16];
     sprintf(appvar_name, "%s%u", APP_VAR_PREFIX, appvar_idx);
 
     video_header.current_file = ti_Open(appvar_name, "r");
     if (!video_header.current_file) return false;
 
     ti_Seek(4, SEEK_SET, video_header.current_file);
     video_header.current_appvar_idx = appvar_idx;
 
     return true;
 }

static bool read_data_bytes(void *dest, uint32_t size) {
    if (!dest || size == 0) return size == 0;

    uint8_t *dest_ptr = (uint8_t *)dest;
    uint32_t bytes_read = 0;

    while (bytes_read < size) {
        uint8_t target_appvar = 255;
        uint32_t appvar_start_offset = 0;


        for (uint8_t i = 0; i < video_header.num_appvars; i++) {
            uint32_t appvar_end_offset = appvar_start_offset + video_header.appvar_sizes[i];
            if (video_header.global_offset >= appvar_start_offset &&
                video_header.global_offset < appvar_end_offset) {
                target_appvar = i;
                break;
            }
            appvar_start_offset = appvar_end_offset;
        }

        if (target_appvar == 255) return false;


        if (video_header.current_appvar_idx != target_appvar) {
            if (!open_appvar_file(target_appvar)) return false;
        }

        uint32_t offset_in_appvar = video_header.global_offset - appvar_start_offset;
        uint32_t bytes_available = video_header.appvar_sizes[target_appvar] - offset_in_appvar;


        uint32_t bytes_to_read = (size - bytes_read < bytes_available) ?
                                 (size - bytes_read) : bytes_available;


        uint32_t expected_file_pos = 4 + offset_in_appvar;
        if (ti_Seek(expected_file_pos, SEEK_SET, video_header.current_file) == EOF) {
            return false;
        }


        if (ti_Read(dest_ptr + bytes_read, 1, bytes_to_read, video_header.current_file) != bytes_to_read) {
            return false;
        }

        bytes_read += bytes_to_read;
        video_header.global_offset += bytes_to_read;
    }

    return true;
}

static bool unpack_pattern_indices_streaming(uint32_t packed_size, uint8_t *output, uint16_t count) {
    if (BITS_PER_PATTERN_INDEX == 8) {

        if (!read_data_bytes(output, count)) return false;


        for (uint16_t i = 0; i < count; i++) {
            if (output[i] >= video_header.pattern_count) {
                output[i] = 0;  
            }
        }
        return true;
    }


    uint32_t bit_accumulator = 0;
    uint8_t accumulated_bits = 0;
    uint8_t* restrict out_ptr = output;

    for (uint16_t i = 0; i < count; i++) {
        while (accumulated_bits < 7) {
            uint8_t byte_data;
            if (!read_data_bytes(&byte_data, 1)) return false;
            bit_accumulator |= ((uint32_t)byte_data << accumulated_bits);
            accumulated_bits += 8;
        }

        uint8_t pattern_idx = bit_accumulator & 127;
        if (pattern_idx >= video_header.pattern_count) {
            pattern_idx = 0; 
        }
        *out_ptr++ = pattern_idx;
        bit_accumulator >>= 7;
        accumulated_bits -= 7;
    }

        return true;
}


static void init_vectorized_unpacking_lut(void) {
    if (lut_initialized) return;
    

    for (uint16_t byte_val = 0; byte_val < 256; byte_val++) {
        bit_unpack_lut_7bit[byte_val][0] = byte_val & 0x7F;
        bit_unpack_lut_7bit[byte_val][1] = (byte_val >> 7) & 0x01;
    }
    
    lut_initialized = true;
}


static bool unpack_pattern_indices_vectorized(uint32_t packed_size, uint8_t *output, uint16_t count) {
    if (!lut_initialized) init_vectorized_unpacking_lut();
    
    if (BITS_PER_PATTERN_INDEX == 8) {
        if (!read_data_bytes(output, count)) return false;
        
        uint8_t* restrict out_ptr = output;
        const uint8_t pattern_limit = video_header.pattern_count;
        
        uint16_t i = 0;
        #pragma GCC unroll 8
        for (; i + 7 < count; i += 8) {
            if (out_ptr[i] >= pattern_limit) out_ptr[i] = 0;
            if (out_ptr[i+1] >= pattern_limit) out_ptr[i+1] = 0;
            if (out_ptr[i+2] >= pattern_limit) out_ptr[i+2] = 0;
            if (out_ptr[i+3] >= pattern_limit) out_ptr[i+3] = 0;
            if (out_ptr[i+4] >= pattern_limit) out_ptr[i+4] = 0;
            if (out_ptr[i+5] >= pattern_limit) out_ptr[i+5] = 0;
            if (out_ptr[i+6] >= pattern_limit) out_ptr[i+6] = 0;
            if (out_ptr[i+7] >= pattern_limit) out_ptr[i+7] = 0;
        }
        
        for (; i < count; i++) {
            if (out_ptr[i] >= pattern_limit) out_ptr[i] = 0;
        }
        return true;
    }

    
    if (packed_size > PATTERN_UNPACK_BUFFER_SIZE) {
        dbg_printf("WARNING: packed_size %lu > buffer size %u, falling back to streaming\n", packed_size, PATTERN_UNPACK_BUFFER_SIZE);
        return unpack_pattern_indices_streaming(packed_size, output, count);
    }
    
    if (!read_data_bytes(unpack_buffer, packed_size)) {
        return false;
    }

    uint64_t bit_accumulator = 0; 
    uint8_t accumulated_bits = 0;
    uint8_t* restrict out_ptr = output;
    const uint8_t* restrict packed_ptr = unpack_buffer;
    const uint8_t* const packed_end = unpack_buffer + packed_size;
    const uint8_t pattern_limit = video_header.pattern_count;

    uint16_t output_idx = 0;

    for (uint16_t i = 0; i < count; i++) {
        while (accumulated_bits < 7 && packed_ptr < packed_end) {
            bit_accumulator |= ((uint64_t)*packed_ptr) << accumulated_bits;
            accumulated_bits += 8;
            packed_ptr++;
        }

        if (accumulated_bits < 7) {
            break;
        }

        uint8_t pattern_idx = bit_accumulator & 0x7F;
        if (pattern_idx >= pattern_limit) {
            pattern_idx = 0; 
        }
        
        *out_ptr++ = pattern_idx;
        output_idx++;
        
        bit_accumulator >>= 7;
        accumulated_bits -= 7;
    }

    return (output_idx == count);
} 


static bool load_next_frame(void) {
    if (video_header.uses_temporal_delta) {
        uint16_t changed_count;
        if (!read_data_bytes(&changed_count, 2)) return false;

        if (changed_count == 0) return true;
        if (changed_count > TOTAL_BLOCKS) {
            dbg_printf("FATAL: invalid changed_count %u > TOTAL_BLOCKS %u\n", changed_count, TOTAL_BLOCKS);
            return false;
        }
        



        static uint16_t changed_indices_buffer[TOTAL_BLOCKS];
        static uint8_t pattern_indices_buffer[TOTAL_BLOCKS];

        uint16_t *changed_indices = changed_indices_buffer;
        if (!read_data_bytes(changed_indices, changed_count * 2)) return false;

        uint32_t packed_size;
        if (!read_data_bytes(&packed_size, 4)) return false;

        uint8_t *temp_pattern_buffer = pattern_indices_buffer;
        if (!unpack_pattern_indices_vectorized(packed_size, temp_pattern_buffer, changed_count)) {
            return false;
        }


        memcpy(frame_buffer, previous_frame, TOTAL_BLOCKS);


        const uint16_t* restrict indices = changed_indices;
        const uint8_t* restrict patterns = temp_pattern_buffer;
        uint8_t* restrict frame = frame_buffer;
        const uint8_t pattern_limit = video_header.pattern_count;

        uint16_t i = 0;
        #pragma GCC unroll 8
        for (; i + 7 < changed_count; i += 8) {

            uint16_t idx0 = indices[i], idx1 = indices[i+1], idx2 = indices[i+2], idx3 = indices[i+3];
            uint16_t idx4 = indices[i+4], idx5 = indices[i+5], idx6 = indices[i+6], idx7 = indices[i+7];
            uint8_t pat0 = patterns[i], pat1 = patterns[i+1], pat2 = patterns[i+2], pat3 = patterns[i+3];
            uint8_t pat4 = patterns[i+4], pat5 = patterns[i+5], pat6 = patterns[i+6], pat7 = patterns[i+7];
            
            if (idx0 < TOTAL_BLOCKS && pat0 < pattern_limit) frame[idx0] = pat0;
            if (idx1 < TOTAL_BLOCKS && pat1 < pattern_limit) frame[idx1] = pat1;
            if (idx2 < TOTAL_BLOCKS && pat2 < pattern_limit) frame[idx2] = pat2;
            if (idx3 < TOTAL_BLOCKS && pat3 < pattern_limit) frame[idx3] = pat3;
            if (idx4 < TOTAL_BLOCKS && pat4 < pattern_limit) frame[idx4] = pat4;
            if (idx5 < TOTAL_BLOCKS && pat5 < pattern_limit) frame[idx5] = pat5;
            if (idx6 < TOTAL_BLOCKS && pat6 < pattern_limit) frame[idx6] = pat6;
            if (idx7 < TOTAL_BLOCKS && pat7 < pattern_limit) frame[idx7] = pat7;
        }


        for (; i < changed_count; i++) {
            uint16_t block_index = indices[i];
            if (block_index < TOTAL_BLOCKS && patterns[i] < pattern_limit) {
                frame[block_index] = patterns[i];
            }
        }
    } else {

        uint32_t packed_size;
        if (!read_data_bytes(&packed_size, 4)) return false;

        if (packed_size == TOTAL_BLOCKS) {
            if (!read_data_bytes(frame_buffer, TOTAL_BLOCKS)) return false;


            for (uint16_t i = 0; i < TOTAL_BLOCKS; i++) {
                if (frame_buffer[i] >= video_header.pattern_count) {
                    frame_buffer[i] = 0;
                }
            }
        } else {
            return false;
        }
    }

    return true;
}

static bool pre_render_pattern_sprites(void) {


    for (uint16_t pattern_index = 0; pattern_index < video_header.pattern_count; pattern_index++) {
        uint32_t pattern = pattern_dictionary[pattern_index];


        pattern_sprites[pattern_index] = gfx_MallocSprite(BLOCK_SIZE, BLOCK_SIZE);
        if (!pattern_sprites[pattern_index]) {
            return false;
        }


        for (uint8_t row = 0; row < BLOCK_SIZE; row++) {
            for (uint8_t col = 0; col < BLOCK_SIZE; col++) {
                uint8_t bit_pos = row * BLOCK_SIZE + col;
                bool pixel_set = (pattern >> (24 - bit_pos)) & 1;


                pattern_sprites[pattern_index]->data[row * BLOCK_SIZE + col] = pixel_set ? 0 : 255;
            }
        }
    }

    return true;
}


static void render_pattern_sprite(uint8_t pattern_index, uint16_t x, uint16_t y) {

    if (pattern_index >= video_header.pattern_count || pattern_index >= PATTERN_COUNT) {
        return;
    }


    if (!pattern_sprites[pattern_index]) {
        return;
    }


    if (x + BLOCK_SIZE <= LCD_WIDTH && y + BLOCK_SIZE <= LCD_HEIGHT) {
        gfx_Sprite_NoClip(pattern_sprites[pattern_index], x, y);
    } else {
        gfx_Sprite(pattern_sprites[pattern_index], x, y);
    }
}


 static void render_frame(void) {
    static bool first_frame = true;
    uint16_t blocks_rendered = 0;


    const uint8_t* restrict frame_data = frame_buffer;
    const uint8_t* restrict prev_data = two_frames_ago;
    const uint16_t* restrict pos_x = screen_positions_x;
    const uint16_t* restrict pos_y = screen_positions_y;


    uint16_t block_index = 0;
    #pragma GCC unroll 8
    for (; block_index + 7 < TOTAL_BLOCKS; block_index += 8) {
        uint8_t pattern_idx;


        pattern_idx = frame_data[block_index];
        if (first_frame || pattern_idx != prev_data[block_index]) {
            render_pattern_sprite(pattern_idx, pos_x[block_index], pos_y[block_index]);
            blocks_rendered++;
        }


        pattern_idx = frame_data[block_index + 1];
        if (first_frame || pattern_idx != prev_data[block_index + 1]) {
            render_pattern_sprite(pattern_idx, pos_x[block_index + 1], pos_y[block_index + 1]);
            blocks_rendered++;
        }


        pattern_idx = frame_data[block_index + 2];
        if (first_frame || pattern_idx != prev_data[block_index + 2]) {
            render_pattern_sprite(pattern_idx, pos_x[block_index + 2], pos_y[block_index + 2]);
            blocks_rendered++;
        }


        pattern_idx = frame_data[block_index + 3];
        if (first_frame || pattern_idx != prev_data[block_index + 3]) {
            render_pattern_sprite(pattern_idx, pos_x[block_index + 3], pos_y[block_index + 3]);
            blocks_rendered++;
        }


        pattern_idx = frame_data[block_index + 4];
        if (first_frame || pattern_idx != prev_data[block_index + 4]) {
            render_pattern_sprite(pattern_idx, pos_x[block_index + 4], pos_y[block_index + 4]);
            blocks_rendered++;
        }


        pattern_idx = frame_data[block_index + 5];
        if (first_frame || pattern_idx != prev_data[block_index + 5]) {
            render_pattern_sprite(pattern_idx, pos_x[block_index + 5], pos_y[block_index + 5]);
            blocks_rendered++;
        }


        pattern_idx = frame_data[block_index + 6];
        if (first_frame || pattern_idx != prev_data[block_index + 6]) {
            render_pattern_sprite(pattern_idx, pos_x[block_index + 6], pos_y[block_index + 6]);
            blocks_rendered++;
        }


        pattern_idx = frame_data[block_index + 7];
        if (first_frame || pattern_idx != prev_data[block_index + 7]) {
            render_pattern_sprite(pattern_idx, pos_x[block_index + 7], pos_y[block_index + 7]);
            blocks_rendered++;
        }
    }


    #pragma GCC unroll 4
    for (; block_index < TOTAL_BLOCKS; block_index++) {
        uint8_t current_pattern_index = frame_data[block_index];
        if (first_frame || current_pattern_index != prev_data[block_index]) {
            render_pattern_sprite(current_pattern_index, pos_x[block_index], pos_y[block_index]);
            blocks_rendered++;
        }
    }

    gfx_SwapDraw();


    memcpy(two_frames_ago, previous_frame, TOTAL_BLOCKS);
    memcpy(previous_frame, frame_buffer, TOTAL_BLOCKS);

    first_frame = false;
}

void play_video(void) {
    uint32_t frame_counter = 0;
    bool paused = false;


    gfx_FillScreen(255);
    gfx_SwapDraw();

    while (frame_counter < video_header.frame_count) {
        dbg_printf("Frame %lu\n", frame_counter);
        clock_t frame_start_time = clock();

        kb_Scan();

        if (kb_IsDown(kb_KeyClear)) break;

        if (kb_IsDown(kb_KeyEnter)) {
            paused = !paused;
            do { kb_Scan(); } while (kb_IsDown(kb_KeyEnter));
        }

        if (!paused) {

            clock_t load_start = clock();
            bool frame_loaded = load_next_frame();
            clock_t load_end = clock();
            clock_t load_time = load_end - load_start;

            if (frame_loaded) {
    
                clock_t render_start = clock();
                render_frame();
                clock_t render_end = clock();
                clock_t render_time = render_end - render_start;
                dbg_printf("Load time: %lu, Render time: %lu sum: %lu\n", load_time, render_time, load_time + render_time);
                frame_counter++;


                clock_t processing_time = load_time + render_time;
                clock_t target_frame_time = CLOCKS_PER_SEC / 15;
                clock_t sleep_time = (processing_time < target_frame_time) ?
                                   (target_frame_time - processing_time) : 0;

                if (sleep_time > 0) {
                    ticksleep(sleep_time);
                }

                static uint32_t debug_counter = 0;
                if (++debug_counter % 100 == 0) {
                    clock_t frame_end_time = clock();
                    clock_t total_frame_time = frame_end_time - frame_start_time;
                    clock_t actual_fps = CLOCKS_PER_SEC / total_frame_time;
                    dbg_printf("Frame %lu: load=%lu, render=%lu, proc=%lu, sleep=%lu, total=%lu, fps=%lu\n",
                              frame_counter, load_time, render_time, processing_time, sleep_time, total_frame_time, actual_fps);
                }


                frame_start_time = clock();

            } else {
                dbg_printf("FATAL: load_next_frame() failed at frame %lu\n", frame_counter);
                break;
            }
        } else {

            for (volatile uint16_t delay = 200; delay > 0; delay--) {
                kb_Scan();
                if (kb_IsDown(kb_KeyClear)) goto cleanup;
                if (kb_IsDown(kb_KeyEnter)) {
                    paused = false;
                    do { kb_Scan(); } while (kb_IsDown(kb_KeyEnter));
                    break;
                }
            }
        }
    }

cleanup:

    return;
}


void cleanup_video_player(void) {
    if (video_header.current_file) {
        ti_Close(video_header.current_file);
        video_header.current_file = 0;
    }
    free_memory();

    gfx_End();
}

 int main(void) {
     if (!init_video_player()) {
         gfx_Begin();
         gfx_SetDrawBuffer();
        gfx_SetTextFGColor(0);
         gfx_PrintStringXY("Memory allocation failed", 10, 20);
         gfx_SwapDraw();
         while (!os_GetCSC());
         gfx_End();
         return 1;
     }
    
     if (!load_video_header()) {
         gfx_PrintStringXY("No video data found", 10, 20);
         gfx_PrintStringXY("Transfer BA0.8xv, BA1.8xv, etc.", 10, 40);
         gfx_SwapDraw();
         while (!os_GetCSC());
         cleanup_video_player();
         return 1;
     }
    
     if (!pre_render_pattern_sprites()) {
         gfx_PrintStringXY("Sprite pre-rendering failed", 10, 20);
         gfx_SwapDraw();
         while (!os_GetCSC());
         cleanup_video_player();
         return 1;
     }
 

    gfx_SetTextFGColor(0);
     gfx_PrintStringXY("Bad Apple Video Player", 25, 20);

     
     char info_str[32];
     sprintf(info_str, "Chunks: %u", video_header.num_appvars);
     gfx_PrintStringXY(info_str, 25, 40);
     
     sprintf(info_str, "Frames: %lu", video_header.frame_count);
     gfx_PrintStringXY(info_str, 25, 60);
     
     gfx_PrintStringXY("Press ENTER to start", 25, 80);
     gfx_PrintStringXY("CLEAR to exit", 25, 100);
     gfx_SwapDraw();
    
     do {
         kb_Scan();
         if (kb_IsDown(kb_KeyClear)) {
             cleanup_video_player();
             return 0;
         }
     } while (!kb_IsDown(kb_KeyEnter));
    
    do { kb_Scan(); } while (kb_IsDown(kb_KeyEnter));
    
    play_video();
    
     cleanup_video_player();
     return 0;
 }