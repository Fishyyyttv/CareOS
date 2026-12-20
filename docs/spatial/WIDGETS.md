# Widgets

A widget is a text file that ends in `.cwidget`. Save one in the `Widgets` folder of your home folder and it appears on the
desktop. Save it again and the new version replaces the old one at once. If there is a mistake in it, the last good version
stays and a message names the line.

The built-in widgets are in `/system/widgets`. To change one, choose Customize in Settings > Display > Widgets. That copies it
into your own folder, and your copy is used instead. Delete the copy to get the built-in one back. CareStudio opens the files
(get it from CareHub).

In the Terminal: `widget` lists them with how often they were drawn and how long it took, `widget on|off|edit <name>`, `widget reload`.

## An example

```
widget "Clock" {
  layer: background
  anchor: top left
  margin: 24 24
  column {
    text { value: ${time.hh}:${time.mm}  font: display  size: 72  color: ${color.on_surface} }
    text { value: ${date.weekday}, ${date.day} ${date.month}  size: 18  color: ${color.accent} }
  }
}
```

`#` starts a comment. Several properties may share a line.

## The widget itself

| Property | Values |
|---|---|
| `layer` | `background` and `bottom` lie under the windows, `top` above them, `overlay` above the bars too |
| `anchor` | `top`, `bottom`, `left`, `right`, or two of them. Without one it is in the middle |
| `margin` | one number, two (top and bottom, left and right) or four (top, right, bottom, left) |
| `on_tick` | runs once a second |

## Elements

| Element | What it is |
|---|---|
| `row`, `column` | what is inside, next to each other or below each other. `gap`, `align`, `padding` |
| `stack` | what is inside, on top of each other. Each can have an `anchor` |
| `list` | repeats what is inside for every entry of `for`. In it, `item.name` and `index` can be used. `max`, `shape: row` |
| `text` | `value`, `size`, `font` (`display`, `mono`), `weight`, `align`, `wrap`, `icon` |
| `image` | `src` (a picture file) or `icon` |
| `rect` | a filled box |
| `progress` | `value` of `max`, `shape: ring` for a circle |
| `bars` | the numbers in `for`, `max` bars, `shape: ring` for a circle |
| `button` | `value`, `icon`, `on_click` |
| `slider` | `value` of `max`, `on_change` with `value` |
| `input` | a field to type in. `placeholder`, `on_submit` with `value` |

All of them take `width`, `height`, `grow`, `visible`, `opacity`, `color`, `background`, `border`, `radius`. `track` is the part of a bar that is not filled.

Text is drawn at the size you give, with Latin, Greek and Cyrillic letters. The sizes that were ready-made before stay exactly as they were.

## What can be shown

`${...}` holds a name or a small calculation: `${sys.cpu > 85 ? color.error : color.accent}`. There are
`+ - * / % == != < <= > >= && || ! ?:` and `max min pad upper lower len`.

| Names | |
|---|---|
| `time.` | `hh h mm ss ampm hour minute second text` |
| `date.` | `day month month_short month_number year weekday weekday_short` |
| `media.` | `title playing active position position_text length length_text`. `artist art lyrics` exist but are always empty: the player does not know them |
| `audio.` | `volume muted spectrum` (64 bands, 0 to 100) |
| `sys.` | `cpu ram ram_used ram_total tasks disk has_disk uptime user` |
| `net.` | `up ip` |
| `battery.` | `present level`. Always 0: there is no battery driver |
| `flow.` | `current name color count list` (`name color current`) |
| `notifications.` | `count unread list` (`title body app when unread`) |
| `pip.` | `mood reply busy` |
| `state.` | what the script has kept with `set` |
| theme tokens | `color.accent`, `radius.panel` and all others. Ratios are in percent |

A widget is worked out again only when something it shows has changed, and then only the part that looks different is drawn.

## The script

```
script {
  func ask(text) {
    set("asked", 1);
    pip_ask(text);
  }
}
```

It is the Care language. `on_click: ask(value)` calls it. A script has no access to files, memory or other programs. It can call only:

`get(name)`, `set(name, value)`, `launch(app)`, `flow(i)`, `volume(percent)`, `mute()`, `media_toggle()`, `media_seek(seconds)`,
`notify(text)` (once every 2 seconds), `dismiss(i)`, `pip_ask(text)`.

## Limits

- A script may take 20000 steps and 64 KB. Past that the widget is paused and the message names the line.
- A widget that takes more than 4 ms eight times in a row, or more than 60 ms once, is paused. Reading a picture file does not
  count. Saving the file or switching the widget off and on wakes it.
- A file may have 16 KB and 96 elements. 24 widgets can be known at once.

## In the code

| File | Does |
|---|---|
| `gui/cwidget.c` | reading the file, the calculations, layout, what differs between two versions. Host-tested |
| `gui/wsource.c` | the names above and when they change |
| `gui/wdraw.c` | drawing into a see-through picture |
| `gui/widgethost.c` | files, reloading, scripts, the pointer and keys, putting the pictures on the desktop |
| `kernel/spectrum.c` | the FFT behind `audio.spectrum`. Host-tested |
| `widgets/` | the built-in files |
