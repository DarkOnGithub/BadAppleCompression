import cv2
import sys
import os
import subprocess
import numpy as np
from collections import Counter
import numba as nb
from tqdm import tqdm
from typing import Dict, Tuple, List
import lzma
import bz2
import zlib

PATTERN_COUNT = 2**6
TEMPORAL_DELTA = True
FRAME_SUBSAMPLE = 2
BLOCK_SIZE = 5
MIN_PATTERN_FREQUENCY = 2
DELTA_THRESHOLD = 0

OUTPUT_WIDTH = 280
OUTPUT_HEIGHT = 200
BITS_PER_PATTERN = BLOCK_SIZE * BLOCK_SIZE
BITS_PER_PATTERN_INDEX = PATTERN_COUNT.bit_length()


def preprocess_video_frame(frame: np.ndarray) -> np.ndarray:
    resized_frame = cv2.resize(frame, (OUTPUT_WIDTH, OUTPUT_HEIGHT), interpolation=cv2.INTER_AREA)
    grayscale_frame = cv2.cvtColor(resized_frame, cv2.COLOR_BGR2GRAY)
    _, binary_frame = cv2.threshold(grayscale_frame, 0, 255, cv2.THRESH_BINARY + cv2.THRESH_OTSU)
    return binary_frame


def extract_block_patterns(frame: np.ndarray) -> np.ndarray:
    blocks_vertical = OUTPUT_HEIGHT // BLOCK_SIZE
    blocks_horizontal = OUTPUT_WIDTH // BLOCK_SIZE

    blocks = frame.reshape(blocks_vertical, BLOCK_SIZE, blocks_horizontal, BLOCK_SIZE)
    blocks = blocks.transpose(0, 2, 1, 3)
    binary_blocks = (blocks > 127).astype(np.uint8).reshape(-1, BITS_PER_PATTERN)


    bit_positions = np.arange(BITS_PER_PATTERN-1, -1, -1, dtype=np.uint32)
    bit_weights = np.uint64(1) << bit_positions
    pattern_codes = np.sum(binary_blocks.astype(np.uint64) * bit_weights, axis=1, dtype=np.uint32)

    return pattern_codes


def compute_temporal_delta(current_patterns: np.ndarray, previous_patterns: np.ndarray) -> Tuple[np.ndarray, np.ndarray]:
    changed_mask = current_patterns != previous_patterns
    changed_indices = np.where(changed_mask)[0].astype(np.uint16)
    changed_patterns = current_patterns[changed_indices]
    return changed_indices, changed_patterns


def run_length_encode(indices: np.ndarray) -> Tuple[np.ndarray, np.ndarray]:
    if len(indices) == 0:
        return np.array([], dtype=indices.dtype), np.array([], dtype=np.uint16)

    unique_values = []
    run_lengths = []
    current_value = indices[0]
    current_count = 1

    for i in range(1, len(indices)):
        if indices[i] == current_value:
            current_count += 1
        else:
            unique_values.append(current_value)
            run_lengths.append(current_count)
            current_value = indices[i]
            current_count = 1

    unique_values.append(current_value)
    run_lengths.append(current_count)

    return np.array(unique_values, dtype=indices.dtype), np.array(run_lengths, dtype=np.uint16)


def run_length_decode(unique_values: np.ndarray, run_lengths: np.ndarray) -> np.ndarray:
    if len(unique_values) == 0:
        return np.array([], dtype=unique_values.dtype)

    decoded = []
    for value, length in zip(unique_values, run_lengths):
        decoded.extend([value] * length)

    return np.array(decoded, dtype=unique_values.dtype)


def analyze_video_patterns(video_path: str) -> Tuple[Counter, List[np.ndarray]]:
    video_capture = cv2.VideoCapture(video_path)
    if not video_capture.isOpened():
        raise ValueError(f"Cannot open video file: {video_path}")

    total_frame_count = int(video_capture.get(cv2.CAP_PROP_FRAME_COUNT))
    pattern_frequency = Counter()
    frame_pattern_data = []

    print(f"Processing {total_frame_count} frames from {video_path}")
    if FRAME_SUBSAMPLE > 1:
        print(f"Using frame subsampling: processing every {FRAME_SUBSAMPLE} frames")

    frame_index = 0

    with tqdm(total=total_frame_count // FRAME_SUBSAMPLE, desc="Analyzing frames", unit="frames") as progress_bar:
        while True:
            frame_read_success, current_frame = video_capture.read()
            if not frame_read_success:
                break

            if frame_index % FRAME_SUBSAMPLE != 0:
                frame_index += 1
                continue

            binary_frame = preprocess_video_frame(current_frame)
            frame_patterns = extract_block_patterns(binary_frame)
            pattern_frequency.update(frame_patterns)

            frame_pattern_data.append(frame_patterns.copy())
            progress_bar.update(1)
            frame_index += 1

    video_capture.release()
    unique_pattern_count = len(pattern_frequency)
    print(f"Found {unique_pattern_count} unique patterns across {len(frame_pattern_data)} processed frames")
    return pattern_frequency, frame_pattern_data


@nb.njit(parallel=True)
def find_nearest_patterns_numba(all_pattern_codes: np.ndarray,
                               frequent_patterns: np.ndarray) -> np.ndarray:
    pattern_count = len(all_pattern_codes)
    frequent_count = len(frequent_patterns)
    nearest_indices = np.empty(pattern_count, dtype=np.uint16)

    for i in nb.prange(pattern_count):
        current_pattern = all_pattern_codes[i]
        min_hamming_distance = BITS_PER_PATTERN + 1
        nearest_index = 0

        for j in range(frequent_count):
            frequent_pattern = frequent_patterns[j]
            bit_difference = current_pattern ^ frequent_pattern

            hamming_distance = 0
            temp_bits = bit_difference
            while temp_bits > 0:
                hamming_distance += temp_bits & 1
                temp_bits >>= 1

            if hamming_distance < min_hamming_distance:
                min_hamming_distance = hamming_distance
                nearest_index = j

        nearest_indices[i] = nearest_index

    return nearest_indices


def create_pattern_dictionary(pattern_frequency: Counter) -> Tuple[Dict, np.ndarray]:
    print(f"Creating pattern dictionary for {len(pattern_frequency)} unique patterns...")
    
    filtered_patterns = {pattern: count for pattern, count in pattern_frequency.items() 
                        if count >= MIN_PATTERN_FREQUENCY}
    
    print(f"Filtered to {len(filtered_patterns)} patterns (min frequency: {MIN_PATTERN_FREQUENCY})")

    all_patterns = np.array(list(filtered_patterns.keys()), dtype=np.uint32)
    most_frequent = Counter(filtered_patterns).most_common(PATTERN_COUNT)
    frequent_patterns = np.array([pattern for pattern, _ in most_frequent], dtype=np.uint32)

    with tqdm(total=len(all_patterns), desc="Finding nearest patterns", unit="patterns") as progress_bar:
        nearest_pattern_indices = find_nearest_patterns_numba(all_patterns, frequent_patterns)
        progress_bar.update(len(all_patterns))

    pattern_dictionary = {}
    for original_pattern, nearest_index in zip(all_patterns, nearest_pattern_indices):
        pattern_dictionary[original_pattern] = frequent_patterns[nearest_index]

    for pattern in pattern_frequency.keys():
        if pattern not in pattern_dictionary:
            min_distance = float('inf')
            closest_pattern = frequent_patterns[0]
            for freq_pattern in frequent_patterns:
                distance = bin(pattern ^ freq_pattern).count('1')
                if distance < min_distance:
                    min_distance = distance
                    closest_pattern = freq_pattern
            pattern_dictionary[pattern] = closest_pattern

    for frequent_pattern in frequent_patterns:
        pattern_dictionary[frequent_pattern] = frequent_pattern

    return pattern_dictionary, frequent_patterns


def pack_pattern_indices(indices: np.ndarray, bits_per_index: int) -> bytes:
    if len(indices) == 0:
        return bytes()

    if bits_per_index == 8:
        return indices.tobytes()

    bit_accumulator = 0
    accumulated_bits = 0
    packed_data = bytearray()

    for index in indices:
        bit_accumulator |= (int(index) << accumulated_bits)
        accumulated_bits += bits_per_index

        while accumulated_bits >= 8:
            packed_data.append(bit_accumulator & 0xFF)
            bit_accumulator >>= 8
            accumulated_bits -= 8

    if accumulated_bits > 0:
        packed_data.append(bit_accumulator & 0xFF)

    return bytes(packed_data)


def unpack_pattern_indices(packed_data: bytes, index_count: int, bits_per_index: int) -> np.ndarray:
    if bits_per_index == 8:
        result = np.frombuffer(packed_data, dtype=np.uint8)
        return result[:index_count]

    indices = []
    bit_accumulator = 0
    accumulated_bits = 0
    byte_position = 0

    for _ in range(index_count):
        while accumulated_bits < bits_per_index and byte_position < len(packed_data):
            bit_accumulator |= (packed_data[byte_position] << accumulated_bits)
            accumulated_bits += 8
            byte_position += 1

        if accumulated_bits < bits_per_index:
            raise ValueError(f"Insufficient data to unpack {index_count} indices")

        index = bit_accumulator & ((1 << bits_per_index) - 1)
        indices.append(index)
        bit_accumulator >>= bits_per_index
        accumulated_bits -= bits_per_index

    return np.array(indices, dtype=np.uint8)


def apply_post_compression(data: bytes) -> Tuple[bytes, str, float]:
    original_size = len(data)
    
    compressors = {
        'lzma': lambda x: lzma.compress(x, preset=6),
        'bz2': lambda x: bz2.compress(x, compresslevel=6),
        'zlib': lambda x: zlib.compress(x, level=6)
    }
    
    best_size = original_size
    best_data = data
    best_method = 'none'
    
    for method, compressor in compressors.items():
        try:
            compressed = compressor(data)
            if len(compressed) < best_size:
                best_size = len(compressed)
                best_data = compressed
                best_method = method
        except Exception:
            continue
    
    compression_ratio = original_size / best_size if best_size > 0 else 1.0
    return best_data, best_method, compression_ratio


def save_compressed_data(frequent_patterns: np.ndarray,
                        frame_data: List[np.ndarray],
                        pattern_dictionary: Dict,
                        output_file: str = "compressed_video.bin") -> None:
    temp_data = bytearray()
    
    temp_data.extend(len(frequent_patterns).to_bytes(2, byteorder='little'))
    
    for pattern in frequent_patterns:
        temp_data.extend(pattern.tobytes())

    pattern_to_index_map = {pattern: i for i, pattern in enumerate(frequent_patterns)}

    frame_count_pos = len(temp_data)
    temp_data.extend((0).to_bytes(4, byteorder='little'))
    temp_data.extend((1 if TEMPORAL_DELTA else 0).to_bytes(1, byteorder='little'))
    previous_frame_patterns = None
    frames_written = 0
    
    for frame_idx, frame_patterns in enumerate(frame_data):
        if TEMPORAL_DELTA:
            changed_indices, changed_patterns = compute_temporal_delta(frame_patterns, previous_frame_patterns)
            temp_data.extend(len(changed_indices).to_bytes(2, byteorder='little'))
            
            if len(changed_indices) > 0:
                temp_data.extend(changed_indices.tobytes())
                frame_indices = []
                for pattern in changed_patterns:
                    if pattern in pattern_to_index_map:
                        frame_indices.append(pattern_to_index_map[pattern])
                    elif pattern in pattern_dictionary:
                        mapped_pattern = pattern_dictionary[pattern]
                        frame_indices.append(pattern_to_index_map[mapped_pattern])
                    else:
                        frame_indices.append(0)
                
                frame_indices = np.array(frame_indices, dtype=np.uint8)
                packed_patterns = pack_pattern_indices(frame_indices, BITS_PER_PATTERN_INDEX)
                temp_data.extend(len(packed_patterns).to_bytes(4, byteorder='little'))
                temp_data.extend(packed_patterns)

                if previous_frame_patterns is None:
                    previous_frame_patterns = np.zeros(len(frame_patterns), dtype=frame_patterns.dtype)
                previous_frame_patterns[changed_indices] = changed_patterns
                
            frames_written += 1
        else:
            frame_indices = []
            for pattern in frame_patterns:
                if pattern in pattern_to_index_map:
                    frame_indices.append(pattern_to_index_map[pattern])
                elif pattern in pattern_dictionary:
                    mapped_pattern = pattern_dictionary[pattern]
                    frame_indices.append(pattern_to_index_map[mapped_pattern])
                else:
                    frame_indices.append(0)
            
            frame_indices = np.array(frame_indices, dtype=np.uint8)

            packed_frame = pack_pattern_indices(frame_indices, BITS_PER_PATTERN_INDEX)
            temp_data.extend(len(packed_frame).to_bytes(4, byteorder='little'))
            temp_data.extend(packed_frame)
            
            frames_written += 1

    actual_frame_count = frames_written
    temp_data[frame_count_pos:frame_count_pos+4] = actual_frame_count.to_bytes(4, byteorder='little')
    print("Applying post-compression...")
    final_data = bytes(temp_data)
    
    with open(output_file, 'wb') as file:
        file.write(final_data)
    
    original_size = len(temp_data)
    final_size = len(final_data)
    total_ratio = original_size / final_size if final_size > 0 else 1.0
    
    print("Compression results:")
    print(f"  Custom algorithm: {original_size:,} bytes")
    print(f"  Final size: {final_size:,} bytes")
    print(f"  Total compression ratio: {total_ratio:.2f}x")
    print(f"  Saved to: {output_file}")

def create_single_appvar(video_data, var_name, output_file, chunk_idx, total_chunks):
    data_size = len(video_data)
    
    if data_size > 65000:
        print(f"Error: Chunk {chunk_idx} is still too large ({data_size} bytes)!")
        return False
    
    temp_bin_file = f"temp_{var_name}.bin"
    
    try:
        with open(temp_bin_file, 'wb') as f:
            f.write(data_size.to_bytes(4, byteorder='little'))
            f.write(video_data)
        
        cmd = [
            'convbin.exe',
            '-i', temp_bin_file,
            '-k', '8xv',
            '-o', output_file,
            '-n', var_name,
            '-r'
        ]
        
        comment = f"Bad Apple chunk {chunk_idx+1}/{total_chunks}"
        cmd.extend(['-b', comment])
        
        print(f"Creating {var_name}: {data_size:,} bytes")
        
        result = subprocess.run(cmd, capture_output=True, text=True)
        
        if result.returncode != 0:
            print(f"Error: convbin failed for {var_name}")
            print(f"Command: {' '.join(cmd)}")
            print(f"Error output: {result.stderr}")
            return False
        
        if not os.path.exists(output_file):
            print(f"Error: {output_file} was not created!")
            return False
        
        final_size = os.path.getsize(output_file)
        print(f"  Created {output_file}: {final_size:,} bytes (data: {data_size:,} bytes)")
        
        return True
        
    except FileNotFoundError:
        print("Error: convbin.exe not found!")
        print("Please ensure convbin.exe is in your PATH or current directory.")
        print("Download from: https://github.com/mateoconlechuga/convbin")
        return False
    except Exception as e:
        print(f"Error creating {output_file}: {e}")
        return False
    finally:
        if os.path.exists(temp_bin_file):
            os.remove(temp_bin_file)


def create_ti_appvar_split(input_file, base_var_name="BA"):
    if not os.path.exists(input_file):
        print(f"Error: {input_file} not found!")
        print("Please run the compression script first.")
        return False
    
    with open(input_file, 'rb') as f:
        video_data = f.read()
    
    data_size = len(video_data)
    print(f"Creating split app variables from {input_file}")
    print(f"Total video data size: {data_size:,} bytes ({data_size/1024:.1f} KB)")
    
    max_chunk_size = 60000
    
    num_chunks = (data_size + max_chunk_size - 1) // max_chunk_size
    print(f"Splitting into {num_chunks} app variables of ~{max_chunk_size/1024:.1f}KB each")
    
    created_files = []
    
    for chunk_idx in range(num_chunks):
        start_offset = chunk_idx * max_chunk_size
        end_offset = min(start_offset + max_chunk_size, data_size)
        chunk_data = video_data[start_offset:end_offset]
        chunk_size = len(chunk_data)
        
        var_name = f"{base_var_name}{chunk_idx}"
        output_file = f"{var_name}.8xv"
        
        print(f"Creating {var_name}: {chunk_size:,} bytes")
        
        if not create_single_appvar(chunk_data, var_name, output_file, chunk_idx, num_chunks):
            return False
        
        created_files.append(output_file)
    
    print(f"\nSuccess! Created {len(created_files)} app variable files:")
    for i, filename in enumerate(created_files):
        print(f"  {filename} (chunk {i})")
    
    print(f"\nTransfer all {len(created_files)} files to your calculator.")
    return True


def main() -> None:
    if len(sys.argv) < 2:
        print("Usage: python compressor.py <video_file> [--ti-only]")
        print("  video_file: Input video file to compress")
        print("  --ti-only: Skip compression, only create TI calculator files from existing compressed_video.bin")
        sys.exit(1)
    
    if len(sys.argv) == 3 and sys.argv[2] == "--ti-only":
        print("Creating TI calculator app variables from existing compressed data...")
        if create_ti_appvar_split("compressed_video.bin"):
            print("\nSuccess! Your video chunks are ready for the calculator.")
        else:
            sys.exit(1)
        return
    
    video_path = sys.argv[1]
    print(f"Compressing {video_path} with {BLOCK_SIZE}x{BLOCK_SIZE} blocks, {PATTERN_COUNT} patterns")
    
    pattern_frequency, frame_pattern_data = analyze_video_patterns(video_path)
    pattern_dictionary, frequent_patterns = create_pattern_dictionary(pattern_frequency)
    save_compressed_data(frequent_patterns, frame_pattern_data, pattern_dictionary)
    
    print("\nCreating TI calculator app variables...")
    if create_ti_appvar_split("compressed_video.bin"):
        print("\nSuccess! Your video is compressed and ready for the calculator.")
    else:
        print("\nCompression completed, but TI file creation failed.")
        sys.exit(1)
    

if __name__ == "__main__":
    main()