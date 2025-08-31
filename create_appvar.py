#!/usr/bin/env python3
"""
Create TI-83 CE App Variable from compressed video data
Converts compressed_video.bin to BADVIDEO.8xv for calculator transfer
Uses convbin.exe for proper TI file format generation
"""

import os
import sys
import subprocess

def create_ti_appvar_split(input_file, base_var_name="BA"):
    """Create multiple TI-83 CE app variable files by splitting large data."""
    
    if not os.path.exists(input_file):
        print(f"Error: {input_file} not found!")
        print("Please run the compression script first:")
        print("python main.py bad.mp4")
        return False
    
    # Read compressed video data
    with open(input_file, 'rb') as f:
        video_data = f.read()
    
    data_size = len(video_data)
    print(f"Creating split app variables from {input_file}")
    print(f"Total video data size: {data_size:,} bytes ({data_size/1024:.1f} KB)")
    
    # TI-83 CE app variable size limit (leave margin for headers)
    max_chunk_size = 60000  # ~60KB per variable
    
    # Calculate number of chunks needed
    num_chunks = (data_size + max_chunk_size - 1) // max_chunk_size
    print(f"Splitting into {num_chunks} app variables of ~{max_chunk_size/1024:.1f}KB each")
    
    created_files = []
    
    for chunk_idx in range(num_chunks):
        # Calculate chunk boundaries
        start_offset = chunk_idx * max_chunk_size
        end_offset = min(start_offset + max_chunk_size, data_size)
        chunk_data = video_data[start_offset:end_offset]
        chunk_size = len(chunk_data)
        
        # Create variable name (BA0, BA1, etc.)
        var_name = f"{base_var_name}{chunk_idx}"
        output_file = f"{var_name}.8xv"
        
        print(f"Creating {var_name}: {chunk_size:,} bytes")
        
        # Create the app variable for this chunk
        if not create_single_appvar(chunk_data, var_name, output_file, chunk_idx, num_chunks):
            return False
        
        created_files.append(output_file)
    
    print(f"\nSuccess! Created {len(created_files)} app variable files:")
    for i, filename in enumerate(created_files):
        print(f"  {filename} (chunk {i})")
    
    print(f"\nTransfer all {len(created_files)} files to your calculator.")
    return True


def create_single_appvar(video_data, var_name, output_file, chunk_idx, total_chunks):
    """Create a single TI-83+ app variable file using convbin.exe for proper format."""
    
    data_size = len(video_data)
    
    # Check size constraints - AppVar data section has limits
    if data_size > 65000:
        print(f"Error: Chunk {chunk_idx} is still too large ({data_size} bytes)!")
        return False
    
    # Create temporary binary file for this chunk
    temp_bin_file = f"temp_{var_name}.bin"
    
    try:
        # Write size header (4 bytes, little-endian) followed by video data
        with open(temp_bin_file, 'wb') as f:
            # Encode data size as 4-byte little-endian integer
            f.write(data_size.to_bytes(4, byteorder='little'))
            # Write the actual video data
            f.write(video_data)
        
        # Use convbin.exe to create the proper TI AppVar file
        cmd = [
            'convbin.exe',
            '-i', temp_bin_file,     # Input binary file
            '-k', '8xv',             # Output format: TI AppVar
            '-o', output_file,       # Output file
            '-n', var_name,          # Variable name on calculator
            '-r'                     # Archive the variable
        ]
        
        # Add custom comment if possible (convbin supports -b flag for comments)
        comment = f"Bad Apple chunk {chunk_idx+1}/{total_chunks}"
        cmd.extend(['-b', comment])
        
        print(f"Creating {var_name}: {data_size:,} bytes")
        
        # Run convbin
        result = subprocess.run(cmd, capture_output=True, text=True)
        
        if result.returncode != 0:
            print(f"Error: convbin failed for {var_name}")
            print(f"Command: {' '.join(cmd)}")
            print(f"Error output: {result.stderr}")
            return False
        
        # Check if output file was created
        if not os.path.exists(output_file):
            print(f"Error: {output_file} was not created!")
            return False
        
        # Get the final file size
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
        # Clean up temporary file
        if os.path.exists(temp_bin_file):
            os.remove(temp_bin_file)

def main():
    input_file = "compressed_video.bin"
    
    if len(sys.argv) > 1:
        input_file = sys.argv[1]
    
    if not create_ti_appvar_split(input_file):
        sys.exit(1)
    
    print("\nSuccess! Your video chunks are ready for the calculator.")

if __name__ == "__main__":
    main()
