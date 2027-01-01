"""Read focus from the compositor before injecting input."""
import json
import os
import subprocess


def active_window():
    if os.environ.get('FINPUT_TEST_SWAY'):
        tree = json.loads(subprocess.check_output(['swaymsg', '-t', 'get_tree', '-r']))
        stack = [(tree, None)]
        while stack:
            node, output = stack.pop()
            if node['type'] == 'output':
                output = node['name']
            if node['focused']:
                return dict(pid=node.get('pid'), title=node.get('name') or '',
                            output=output, fullscreen=bool(node.get('fullscreen_mode')))
            stack.extend((child, output) for child in node['nodes'] + node['floating_nodes'])
        return {}
    return json.loads(subprocess.check_output(['hyprctl', 'activewindow', '-j']))


def active_pid():
    return active_window().get('pid')
