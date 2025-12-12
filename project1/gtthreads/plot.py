import pandas as pd
import matplotlib.pyplot as plt
import numpy as np

# Read the data into pandas DataFrames
df_no_lb = pd.read_csv("cummulative_output.csv")
df_with_lb = pd.read_csv("cummulative_output_with_lb.csv")

def create_stacked_bar_chart(df, matrix_size, title, filename):
    """
    Filters a dataframe by matrix size and generates a stacked bar chart.
    """
    # Filter data for the specific matrix size
    data = df[df['group_name'].str.contains(f'_m{matrix_size}')].copy()
    
    # Extract credit values from the group_name string for proper sorting
    data['credit'] = data['group_name'].str.extract(r'c(\d+)_').astype(int)
    data = data.sort_values('credit').reset_index(drop=True)

    labels = data['group_name']
    cpu_times = data['mean_cpu_time']
    wait_times = data['mean_wait_time']

    # Create the plot
    fig, ax = plt.subplots(figsize=(8, 6))

    # Plot the stacked bars: CPU time on the bottom, Wait time on top
    ax.bar(labels, cpu_times, label='Mean CPU Time (µs)', color='#4c72b0')
    ax.bar(labels, wait_times, bottom=cpu_times, label='Mean Wait Time (µs)', color='#dd8452')

    # Add labels, title, and legend
    ax.set_ylabel('Time (microseconds)')
    ax.set_xlabel('Group Name (Credit_MatrixSize)')
    ax.set_title(title)
    ax.legend()
    
    # Format the y-axis to use commas for thousands
    ax.get_yaxis().set_major_formatter(
        plt.FuncFormatter(lambda x, p: format(int(x), ',')))
    
    # Improve layout and save the figure
    plt.xticks(rotation=0)
    plt.tight_layout()
    plt.savefig(filename)
    plt.close(fig) # Close the figure to free memory
    
    print(f"Generated {filename}")

# --- Main execution loop ---

# Define the matrix sizes and experiment data
matrix_sizes = [32, 64, 128, 256]
experiments = {
    "no_lb": {"df": df_no_lb, "title": "Without Load Balancing"},
    "with_lb": {"df": df_with_lb, "title": "With Load Balancing"}
}

# Generate all 8 plots
for size in matrix_sizes:
    for exp_name, exp_data in experiments.items():
        chart_title = f'Mean Execution Time for Matrix Size {size}x{size}\n({exp_data["title"]})'
        output_filename = f'{exp_name}_{size}.png'
        create_stacked_bar_chart(exp_data["df"], size, chart_title, output_filename)