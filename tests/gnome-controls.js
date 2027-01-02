// Only loaded in the isolated test copy. Activate the same menu items as a
// pointer click and inspect actual Shell actors without exporting screenshots.
Position.prototype.TestControls = function (id) {
    const indicator = this._indicator;
    if (id === 'open')
        indicator.button.menu.open(false);
    else if (id)
        indicator.items.get(id)?.activate(null);
    const actor = this._voice;
    return JSON.stringify({
        mode: indicator.label.text,
        visible: indicator.button.visible,
        entries: [...indicator.items.keys()],
        recording: indicator.mic.visible,
        overlay: actor.visible,
        reactive: actor.reactive,
        x: actor.x, y: actor.y, width: actor.width,
    });
};
