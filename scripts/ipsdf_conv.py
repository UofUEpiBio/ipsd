import base64
import json
import os
import sys


def process_response(response, output_dir):
    os.makedirs(output_dir, exist_ok=True)

    markdown_output = []
    if response.get("stdout", "").strip():
        markdown_output.append(response["stdout"].strip())

    if response.get("error"):
        markdown_output.append(response["error"]["traceback"].strip())

    for index, figure in enumerate(response.get("figures", []), start=1):
        output_file = os.path.join(output_dir, f"image_{index}.png")
        with open(output_file, "wb") as img_file:
            img_file.write(base64.b64decode(figure))

        markdown_output.append(f"![Image {index}](./{output_file})")

    print("\n\n".join(markdown_output))


if __name__ == "__main__":
    process_response(json.load(sys.stdin), "images")
