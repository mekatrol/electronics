"""Report board dimensions, mounting-hole and fiducial offsets, and stackup through IPC.

Run from the repository root with::

    .venv-kicad-ipc/bin/python hardware/kicad/modules/inspection/report_board_info.py

This script is read-only and therefore creates no undo entry.
"""

# Ruff: noqa: E402
# Support direct path execution from any working directory.
if __package__ in {None, ""}:
    import sys
    from pathlib import Path

    modules_directory = next(
        parent
        for parent in Path(__file__).resolve().parents
        if parent.name == "modules"
    )
    sys.path.insert(0, str(modules_directory.parent))

from kipy.board_types import BoardArc
from kipy.proto.board.board_pb2 import BoardStackupDielectricType, BoardStackupLayerType
from kipy.proto.board.board_types_pb2 import BoardLayer, ZoneType

from modules.shared.kicad_ipc import (
    board_edge_bounds,
    connect_board,
    footprints_by_reference,
    to_mm,
)

HOLE_REFERENCE_PREFIX = "H"
FIDUCIAL_REFERENCE_PREFIX = "FID"
DECIMAL_PLACES = 3


def consecutive_footprints(footprints, prefix):
    """Return PREFIX1, PREFIX2, ... until the first missing reference."""
    found = []
    number = 1
    while f"{prefix}{number}" in footprints:
        reference = f"{prefix}{number}"
        found.append((reference, footprints[reference]))
        number += 1
    return found


def format_mm(value):
    """Format a nanometre measurement consistently for the report."""
    return f"{to_mm(value):.{DECIMAL_PLACES}f} mm"


def corner_radii(board, edges):
    """Find arcs joining adjacent sides of the board's bounding rectangle."""
    left, right, top, bottom = edges
    radii = set()
    for arc in board.get_shapes():
        if not isinstance(arc, BoardArc) or arc.layer != BoardLayer.BL_Edge_Cuts:
            continue
        for start, end in ((arc.start, arc.end), (arc.end, arc.start)):
            if start.x in (left, right) and end.y in (top, bottom):
                radii.add(round(to_mm(arc.radius()), DECIMAL_PLACES))
                break
    return ", ".join(f"{radius:.{DECIMAL_PLACES}f} mm" for radius in sorted(radii)) or "N/A"


def report_offsets(title, items, edges):
    """Print offsets from each footprint anchor to its nearest two edges."""
    left, right, top, bottom = edges
    print(f"\n{title}")
    if not items:
        print("  None found.")
    for reference, footprint in items:
        position = footprint.position
        horizontal = min(
            ("left", position.x - left),
            ("right", right - position.x),
            key=lambda x: x[1],
        )
        vertical = min(
            ("top", position.y - top),
            ("bottom", bottom - position.y),
            key=lambda x: x[1],
        )
        print(
            f"  {reference}: {horizontal[0]} {format_mm(horizontal[1])}, "
            f"{vertical[0]} {format_mm(vertical[1])}"
        )


def report_stackup(board):
    """Print enabled stackup entries in physical order, including dielectric plies."""
    stackup = board.get_stackup()
    zones_by_layer = {}
    for zone in board.get_zones():
        if zone.type != ZoneType.ZT_COPPER:
            continue
        for layer_id in zone.layers:
            zones_by_layer.setdefault(layer_id, []).append(zone)
    layers = [layer for layer in stackup.layers if layer.enabled]
    print("\nBoard stackup (top to bottom)")
    if not layers:
        print("  No enabled stackup layers reported.")
        return
    copper_count = sum(
        layer.type == BoardStackupLayerType.BSLT_COPPER for layer in layers
    )
    print(f"  Copper layers: {copper_count}")
    for layer in layers:
        try:
            kind = BoardStackupLayerType.Name(layer.type).removeprefix("BSLT_").lower()
        except ValueError:
            kind = "unknown"
        name = layer.user_name or kind.capitalize()
        details = [kind, format_mm(layer.thickness)]
        if layer.material_name:
            details.append(layer.material_name)
        if layer.dielectric:
            dielectric = layer.dielectric
            try:
                dielectric_type = (
                    BoardStackupDielectricType.Name(dielectric.type)
                    .removeprefix("BSDT_")
                    .lower()
                )
            except ValueError:
                dielectric_type = "unknown"
            if dielectric_type not in {"unknown", "none"}:
                details.append(dielectric_type)
        if layer.type == BoardStackupLayerType.BSLT_COPPER:
            zones = zones_by_layer.get(layer.layer, [])
            if zones:
                zone_descriptions = []
                for zone in zones:
                    net = zone.net.name if zone.net is not None and zone.net.name else "no net"
                    zone_name = zone.name or "unnamed"
                    zone_descriptions.append(f"{zone_name} (net: {net})")
                details.append("zones: " + "; ".join(zone_descriptions))
            else:
                details.append("zones: none")
        print(f"  {name}: {', '.join(details)}")
        if layer.dielectric:
            for index, ply in enumerate(layer.dielectric.layers, 1):
                properties = [format_mm(ply.thickness)]
                if ply.material_name:
                    properties.append(ply.material_name)
                properties.extend(
                    (f"εr {ply.epsilon_r:g}", f"loss tangent {ply.loss_tangent:g}")
                )
                print(f"    Sublayer {index}: {', '.join(properties)}")
    if stackup.finish.type_name:
        print(f"  Finish: {stackup.finish.type_name}")


def main():
    """Read the open board and print its dimensions and stackup."""
    _client, board = connect_board()
    # IPC shape bounding boxes describe the geometric Edge.Cuts centreline and
    # do not add the visible stroke width, so no line-width compensation is
    # required (unlike the legacy SWIG GetBoardEdgesBoundingBox result).
    edges = board_edge_bounds(board)
    footprints = footprints_by_reference(board)
    holes = consecutive_footprints(footprints, HOLE_REFERENCE_PREFIX)
    fiducials = consecutive_footprints(footprints, FIDUCIAL_REFERENCE_PREFIX)

    print("Board dimensions")
    print(f"  Width : {format_mm(edges[1] - edges[0])}")
    print(f"  Height: {format_mm(edges[3] - edges[2])}")
    print(f"  Corner radius: {corner_radii(board, edges)}")
    report_offsets("Mounting holes", holes, edges)
    print("\nHole-to-hole spacing")
    for index, (first_ref, first) in enumerate(holes[:-1]):
        for second_ref, second in holes[index + 1 :]:
            print(
                f"  {first_ref} to {second_ref}: X "
                f"{format_mm(abs(second.position.x - first.position.x))}, "
                f"Y {format_mm(abs(second.position.y - first.position.y))}"
            )
    report_offsets("Fiducials", fiducials, edges)
    report_stackup(board)


if __name__ == "__main__":
    main()
