# 4.1.0

## Warcraft III

- **Trees, bridges and cliffs have their real textures.** The viewer now finds them the way the game does, for Classic, Reforged and Definitive Edition. Many Reforged trees and bridges used to come out red or white.
- **All 22 tilesets.** Pick one from the *Warcraft III* button in the Preview ribbon, and the textures and the lighting follow it. When a tree or bridge has more than one texture, a *Texture* menu lists them, and *On Blight* shows how it looks on blighted ground. Exports to StarCraft II and to 3D print use what you see.
- **The game's own picture.** Reforged models are drawn with the game's bloom, normal map strength and fog. *Tone mapping (HD)*, on at first, softens the brightest parts. Turn it off in *Settings* ▸ *Warcraft III* for the lighter picture of the game.
- **Two kinds of ambient occlusion.** Choose between *GTAO*, as before, and *ASSAO*, the game's own. Smoke and glows are no longer darkened by what is behind them.
- **Smoother edges.** *Anti-aliasing (HD)* smooths edges as the game does. *Supersampling (HD)* draws the scene up to twice as wide and high and scales it down.
- **Everything on from the start.** Ambient occlusion, bloom, tone mapping, anti-aliasing and shadows with three cascades are now on when you first open the program.
- **Classic models** no longer cast shadows, as the game draws none in Classic graphics.

## StarCraft II and Heroes of the Storm

- **The games' own colours.** Each light now brings its own colour grading and contrast, and bright spots turn white as they do in the game. Highlights shine on the right materials: many were too dim, some too bright. Expect every model to look different.
- **Lit from the right side.** The lights stood a quarter turn off, so units were lit from the side instead of from the front.
- **Shadows, glow and ambient occlusion.** All three are drawn the games' way and are on by default. A model's own spot lights cast shadows too.
- **Portraits.** A portrait takes the light its game data names, and its own camera shows the right view and blurs what is out of focus.
- **Layered materials and see-through effects** are put together and sorted the way the games do it, so heat haze, hair, glass and glows sit in the right order. Parts the game hides stay hidden.
- **Web viewer.** It draws StarCraft II and Heroes models with the same shadows, ambient occlusion and bloom, and its shadow and bloom switches now work for them too.
- **Smaller fixes.** Local lights, lights that pass through smoke, wind on particles and ribbons, heat haze around fires, and the trails of Heroes missiles.
- **New options**, all off at first: a ground that shows the shadow, the fog of the light's map, creep on rocks and floors, and anti-aliasing. Lights that change over the day have a time slider. Mineral fields and geysers stand on the ground of the tileset you pick.
- **Anti-aliasing** no longer blurs the program's own text and buttons.
- **Several animations at once.** *Advanced*, in the ribbon, opens a panel under the view with a bar for each track set the model plays. Drag a bar to move through it; a bar that shows nothing says why. Add `.m3a` files from a folder or straight from the game's own files. The panel takes the place of the *Anims* window.
- **Animations play as in the game.** Keys and loops are read by the game's own rules, so parts that flickered, such as the Marine's shield in cover, no longer do.
- **Effects without a mesh** are now in view when you open them, framed by what their particles cover.
- **Older and unusual files.** Some models came out as a heap of shards and are now whole. Lens flares, projectors, cameras, particles and ribbons from old files are read the way the game reads them.
- **New materials** start with the values the game's own Art Tools give them.

## StarCraft II and Heroes to Warcraft III

- **Colours and shine.** Models shine as they do in StarCraft II, their colours are much closer to the original, the team's glow comes along, and hidden parts stay out.
- **Effects.** Particles and trails turned into PopcornFX play much closer to the original. They stop at the ground, start other effects, carry small models, bend the picture as heat haze does, and follow noise and force fields. Beams no longer scatter, and stray streaks are gone.
- **Cinematic models.** Models from the cinematics and the story keep their layered materials, their moving pictures, and the parts that fade with the angle you see them from.
- **Faces.** A face keeps its shape when it speaks in Warcraft III. Neither an export nor *Reduce Bones* takes away a bone that a face needs.
- **Lights.** A model's lights reach as far as they do in StarCraft II. Before, they lit far too much around them.
- **Layered and moving textures.** Skins are no longer stretched or striped by a reflection or a glow that moves, and glowing edges are as strong as the original's. Portals, energy rings and star fields keep their pattern, where many came out as grey sheets.
- **Loops that never stop.** What StarCraft II plays all the time beside a model's animations now does so in Warcraft III too.
- **New defaults.** The export now starts with the face animation, PopcornFX effects and one file for all effects.
- **Export again.** Models you converted with an earlier version keep the old faults.

## World of Warcraft

- **File names included.** The program comes with the community's newest listfile, so the Storage Explorer shows the game's files without any setup.
- **Light by place.** *Place*, in the *Lighting* menu, lists the game's zones, dungeons and their floors by name, and lights the model as it is lit there. Before, you had to type numbers.
- **Creature looks.** Mogu, mantid and many other creatures showed all their armour, heads and horns at once. Each look now shows its own, and *Skin* lists them.
- **Old character models.** The models from before Warlords of Draenor were white, and now wear their skins, faces and hair again. The old orcs, tauren, blood elves, and troll and draenei women stay broken, because the game's own files lack parts of them.
- **Upright orcs.** *Upright* now works in the Wardrobe.
- **Trails and ground effects** are drawn as version 12.1 of the game draws them: trails with all their textures, and particles that belong on the ground lie on it.
- **Patch 12.1.7.** The light of the zones and the looks of enchants work with the game's newest files.
- **Preview pictures** of models with effects no longer let the panel behind them show through.

## World of Warcraft to Warcraft III

- **Trails.** The ribbons behind missiles, weapons and spells are now written into `.mdx` files, for Classic and Reforged.
- **Effects that show.** Many spells came out with parts that were invisible, too dark, turned the wrong way, or a plain square on the ground. They now look much closer to the original.
- **Ground effects and heat haze.** PopcornFX effects now lie on the ground and bend the picture as in the game. Where Warcraft III cannot bend it, as in Classic, that part is left out instead of showing as a square.
- **Sharper pictures.** Effects that mix several textures keep more of their detail when they are baked into one.
- **Smooth flipbook.** This new choice under *Effect cards* uses fewer and smaller frames that fade into one another. The textures get smaller, but the game draws the effect twice.
- **Animations.** What plays once no longer repeats, and the animations of a spell are named *Birth*, *Stand* and *Death*, as Warcraft III expects.
- **StarCraft II too.** Cards that always face the camera keep doing so in `.m3` files.
- **New defaults.** The export now starts with PopcornFX effects in one file.
- **Export again.** Models you exported or saved as `.wem` with an earlier version keep the old faults. Open the original and export it again.

## Overwatch

- **Materials.** Models look much closer to the game. Glass, holograms, ice, layered walls, decals, eyes, hair and skins have shaders of their own, more than 1,000 in all, and a model opens in the look the game gives it.
- **Other looks.** *Parts* now also lists the looks the game has for a model and the skins that share it, such as the teams of a league.
- **Names.** Nearly every model has a name, and so do most animations and parts. The names come with the program, and you can still add your own.
- **Animations.** Heroes stand as they do in the game's hero gallery, and their emotes, intros and poses are in the list. Movements that are laid over another one, such as aiming, now play over the right one.
- **Hair, straps and pouches** swing with the movement, as capes and coats already did.
- **Exports** now carry dyes, team colours and the patterns on walls in the colour map.

## Smart Storage

- **World of Warcraft.** *Smart* now sorts creatures, mounts, items, spell effects, objects, buildings and places by the game's own names. The filter also finds a model by any item, creature or boss that uses it. Classic versions of the game keep their plain folders.
- **Diablo II: Resurrected** is sorted too: monsters, bosses, classes, items, objects, skills and effects, and every place by its act. Objects, items and missiles open whole, with their effects. Many did not open before, and no missile did.
- **Diablo IV.** The folders are new and easier to find your way in. An outfit opens on a character who wears it, and all the effects of a skill play together.
- **Diablo III.** Models are sorted by what they show, so angels are no longer among the humans, and each model is listed once.
- **Overwatch.** Heroes, maps, buildings and objects are sorted by their new names, in far fewer folders.
- **StarCraft II and Heroes.** Every hero has a folder of their own, and so has each unit or building with several models. It holds the skins, portraits and effects, and a death model is under the model it belongs to.

## The program

- **A fresh start.** The first time you open this version, the graphics and export settings go back to their defaults. Your language, sound volume, looping, graphics device, folders, keys and window layout stay.
- **What's new.** This window opens after an update and lists the changes in every version. *Help* ▸ *What's New* opens it again.
- **More themes.** *Preferences* ▸ *Themes* has four new colour themes: *Columbine*, *Blossom*, *Lotus* and *Ember*, which has the colours of fire. The interface can also be black, with *Carbon*. The dark one is now called *Midnight*, and the theme for deuteranopia, once *Ember*, is now *Canyon*. What you had picked stays picked.
- **Smaller downloads.** Each version now brings only the shaders its own system can use.
- **Easier on your computer.** The program uses almost no processor time while it is minimised or hidden, and little while it is paused or behind another program. On a computer that draws without a graphics card, a playing model took 23 % of a four-core processor in our test, down from 94 %. The menu bar then says *Software drawing (slow)*. *Frame rate*, in *Settings*, sets a limit of your own.
- **A narrower ribbon.** *Play* and *Restart* now sit under the *Animation* list, which leaves more room for the rest.
- **Warcraft III exports** now start with *Bake physics* on. Levels of detail are made at 85, 70 and 55 % of the triangles when you turn them on, and the program remembers the sizes you pick.
- **Critical fixes.** Fixed an issue where using the bone reducer could delete bones used by facefx.

# 4.0.0

Changes made between 18 and 26 December 2026.

WhiteoutFlakes+ now opens models from Diablo IV and Overwatch, lets you dress characters from four games, and brings a full set of modelling tools, a smarter Storage Explorer and a new look.

## Highlights

- **Diablo IV and Overwatch.** Open their heroes, monsters and items straight from your installed games, animated and with moving cloth, and turn them into Warcraft III or StarCraft II models.
- **The Wardrobe.** Dress characters from Diablo IV, World of Warcraft, Diablo III and Diablo II: Resurrected in the games' own armour, weapons and sets, then export the result.
- **Modelling.** Mirror your work as you go, move an area softly, snap to the mesh, and build with more than a dozen new tools.
- **Smart Storage.** Browse a game's files by what they are, such as monsters, items or heroes, instead of digging through folders.
- **A new look.** Redrawn icons with a touch of colour, tidier panels, and hundreds of new tooltips.
- **Faces that speak.** Play a character's voice lines and watch its face move, in Warcraft III and StarCraft II.
- **Speed.** Heavy scenes, dense meshes and large files run much faster and use far less memory.

## Diablo IV and Overwatch

- **Diablo IV models.** Open monsters, characters, mounts, items and scenery from the Storage Explorer, animated and lit the way the game lights them. *Anti-aliasing (D4)* smooths edges and hair as the game does.
- **Diablo IV effects.** Particles, trails, decals, distortion and water ripples play with the model. The *Effects* button shows what happens when it dies, is highlighted or is destroyed.
- **Overwatch models.** Open heroes with their weapons, the objects that stand in maps, souvenirs and charms. *Parts* shows or hides each piece. The materials are a close match, and the game's effects are not drawn yet.
- **Export and convert.** Save models from both games as glTF, FBX, OBJ or `.wem`, or turn them into Warcraft III (Classic or Reforged) and StarCraft II models. Their textures are remade for the game you pick, and moving cloth is written into the animations. Their effects are not converted, and editing these models is not possible yet.

## The Wardrobe

- **Diablo IV.** Pick a class, then the face, hair, skin, markings and makeup, and dress it in armour, weapons and pigments. Mounts have barding and trophies, and druids have their werebear and werewolf forms.
- **World of Warcraft.** Choose a race, body and class, and try on its armour, weapons, enchants and sets. Paste in an outfit copied from the game, or copy yours to use there.
- **Diablo III and Diablo II: Resurrected.** Try item sets and weapons on every class, with Diablo III's wings, pennants and dyes and Diablo II's 21 item colours.
- **Your outfits.** Search every look by name, undo any choice, save an outfit for later, and export the character with everything it wears.

## World of Warcraft to Warcraft III

- **Trails.** The ribbons behind missiles, weapons and spells are now written into `.mdx` files, for Classic and Reforged. Layered textures are baked into one picture.
- **Effects that show.** Many spells came out with parts that were invisible, too dark, turned the wrong way, or a plain square on the ground. They now look much closer to the original.
- **Animations that stop.** Births, impacts and other effect animations that play once in World of Warcraft no longer repeat after a conversion.
- **StarCraft II too.** Cards that always face the camera keep doing so in `.m3` files.
- **Export again.** Models you exported or saved as `.wem` with an earlier version keep the old faults. Open the original and export it again.

## Modelling

- **Live Symmetry.** Edit one side and the other follows. Mirror across up to three planes, or repeat the work round an axis.
- **Soft Selection.** Move part of a mesh and let its surroundings follow gently. Colours on the mesh show how far it reaches.
- **Tidy a shape.** *Relax*, *Straighten*, *Space Evenly*, *Circularize* and *Set Flow* even out what you select. *Conform* lays it on another mesh, and *Solidify* gives a thin sheet thickness.
- **Build faster.** New tools: *Bevel*, *Poke*, *Array*, *Grid Fill*, *Stitch Borders*, *Swift Loop*, *Loop Segment* and *Dissolve Loop*. *Extrude*, *Inset* and *Bridge* now work on edges too, with many more options, and *Extrude* can go straight along an axis.
- **Cut and Create Polygon.** Cuts snap better, and you can draw a polygon corner by corner, even in empty space. One right click or <kbd>Esc</kbd> leaves the tool.
- **Snapping and pivots.** Snap to vertices, edges, midpoints, polygon centres or the surface, and turn or scale around any point you choose.
- **Reference images.** Place concept art behind, in or over your model. One sheet can be split into front, side and top views, and a `.wem` keeps them with the model.

## Smart Storage

- **Files sorted for you.** Switch the Storage Explorer to *Smart* to see Diablo monsters by family and items by type, or Overwatch heroes with their skins. Warcraft III models show their classic, Reforged and Definitive versions together. *Raw* brings back the plain folders.
- **Find things quickly.** Keep favourites, go back to recent files, or show only what the last game patch added or changed. You can also give Overwatch's unnamed files names of your own.
- **Opens at once.** Once you have opened a game, its file list is there right away the next time, while the rest loads behind it.

## A new look

- **New icons.** Every icon is redrawn to be easier to read, with a touch of your theme's colour for what it does: add, change or remove. If you prefer them plain, turn off *Coloured icons* in *Preferences* ▸ *Themes*.
- **Tidier panels.** Tools and settings are grouped into clear sections, what you picked in a list stands out, and long names can be read.
- **More help as you work.** Hundreds of new tooltips explain what things do, and a modelling tool that cannot run tells you what to select.

## Editing and animation

- **Shift-click to select a path.** Click one point, then <kbd>Shift</kbd>-click another, and everything between them is selected. It works on meshes, UVs, normals, skin and bones.
- **Change several things at once.** Pick several nodes, effects or materials of the same kind and edit them together.
- **An easier timeline.** Zoom and pan it, and copy keys to another time, animation or model.

## Faces

- **Voice lines.** The *Face* buttons play a line with its voice. Search the lines made for this character, or all of the game's.
- **Keep the face with the model.** Save it beside your `.wem`, or export it with the model to Warcraft III or StarCraft II.

## Speed and stability

- **Faster and lighter.** In our test, a heavy cinematic of Naxxramas went from 15 to 60 frames per second, and from 6.3 to 1.9 GB of memory. Working on dense meshes no longer stutters, and models open sooner.
- **Fewer freezes and crashes.** Opening a large FBX file and running *Anim Transfer* can now be cancelled. A damaged file no longer closes the program, and if your graphics setting does not work, the program starts with another one and tells you.

## Also new

- **Orthographic view** for StarCraft II and Heroes of the Storm models.
- **World of Warcraft trails** are drawn as version 12.1 of the game draws them, with all their textures.
- **Diablo weather.** Light Diablo III and Diablo IV models with any of the games' own weathers, and pick the time of day for Diablo IV.
- **Lighting at hand.** The menus in the corner of the view now set the exposure, the lighting and the background too.
- **Classic Warcraft III textures.** A Classic `.mdx` export always comes with `.blp` or `.tga` textures, the kinds the classic game reads.
- **A guide page for each game** says which files open, what you can set and what you can export.
- **For developers.** In WhiteoutLib and its Rust, C#, Java, Python and JavaScript packages, two flags of `.m2` animations have the names of what they do: `SequenceFlag` `Unk_0x1` is now `PlaysOnce`, and `Looping` is now `KeysInFile`. Code that uses the old names must be changed.
- **Your own language.** Translate the interface yourself and add it from the *Language* menu. Thai, Hindi, Arabic and Hebrew are supported too.
- **Web viewer.** It starts faster, plays facial animation, and accepts StarCraft II's `.m3a` animation files.
- **AI agents** connected over MCP can use the new modelling tools.
- **Windows 7.** The Windows download is now built to start on Windows 7 SP1 and later.

# 3.2.4

Changes made between 12 and 18 December 2026.

This update lets you set how animations blend into one another, and fixes the interface on Macs with a Retina display.

- **Blend times.** *Sequences* now sets how long the switch from one animation to the next takes, and the view plays it. Warcraft III has one time for the whole model. StarCraft II has a *Blend in* and a *Blend out* for each animation; the `.m3` keeps the blend in alone, because the game takes the other from its own data.
- **Frequency.** For StarCraft II animations that share a name, *Frequency* sets how often the game picks each one.
- **Retina displays.** On macOS the interface was twice too large and was cut off outside one corner of the window. It now has the right size, with sharp text.

# 3.2.3

Changes made between 11 and 12 December 2026.

This update lets you animate materials and effects without leaving their workspaces, and draws StarCraft II particles closer to the game.

- **Animate where you edit.** In Materials and Effects, a value that can be animated has a curve button beside it, which opens its curve in a window over the workspace. A red frame shows that the value is already animated.
- **A larger material preview.** *Window* shows the sample in a window of its own, as large as you drag it.
- **StarCraft II particles.** Checked against the game and corrected, from the order they are drawn in to the particles of older files. Particles that the game blends over the screen as one layer are now drawn that way.
- **Linux.** Fixed a crash at startup on some systems, such as Arch Linux.

# 3.2.2

Changes made between 9 and 11 December 2026.

This update adds ropes and springy chains to IK, turns long runs of keys into curves, groups nodes, and brings Reposing to StarCraft II models.

## Animation

- **Rope IK.** Hang a chain as a rope between its top and its goal: a bow string, a cable, a guitar string. Taut it runs straight, and slack it sags under its weight.
- **Stretchy and springy chains.** With any kind of IK, the bones can lengthen to reach their goal, or swing, sag and spring back as the animation plays. An export writes the motion into keys.
- **One window to set up IK.** *Add IK* in the Nodes workspace picks the kind, the chain, the controls and the settings, and starts with the best match for the joint. It can turn the new IK on in every animation at once, and nothing moves.
- **Fit Curves.** This new Workshop tool turns long runs of keys into curves that play the same within a tolerance you set, so an animation is easier to edit. It works on Warcraft III and StarCraft II models. An `.m3` holds no curves, so an export turns them back into straight keys.

## Nodes

- **Groups.** Put nodes in a named group, then select, hide, freeze or see through all of them at once.
- **See-Through.** A node can be drawn faint and in lines only, so you see what is behind it and can still select it.

## StarCraft II

- **Reposing.** Move a joint with the mesh following, and make the result the new rest pose. The T-Pose tool still works on Warcraft III models only.
- **Materials.** A layer can hold a texture, a single colour or the game's own noise, and volume noise materials are now drawn.
- **Curve Editor.** It lists every visibility, material and layer track of the model, under the names the Materials workspace uses.

## Also new

- **Fracture.** *Speed* sets how fast the pieces fly, from slow motion to four times real time (StarCraft II runs its own physics, at its own pace). The model stays at rest while you set the fracture up, and a hidden mesh no longer takes a click meant for the one in front of it.
- **Diablo II: Resurrected effects.** Open the game's `.particles` files from the Storage Explorer to watch an effect by itself.

# 3.2.1

Changes made between 6 and 9 December 2026.

This update keeps the program up to date by itself, welcomes new users, and makes the camera, the bones and IK easier to work with.

## Getting started

- **Automatic updates.** On Windows, new versions download in the background and install when you close the program. On macOS and Linux you get a notice with the download page.
- **Welcome window.** Pick your language, look and mouse hand on first start, then open a game or a model.

## Working in the view

- **Easier camera control.** New buttons under the view cube orbit, pan, zoom, frame and reset the view. There is also a perspective/orthographic switch and an optional look-around drag.
- **Resize by dragging.** Drag the dots on bones, helpers, colliders and emitters to change their size.
- **Clearer bones.** *Solid Bones* draws bones as shaded solids, and you can colour many bones at once, with a gradient.

## Animation

- **IK setup in Nodes.** Add IK and look-at targets from the Nodes workspace, then turn them on per animation.
- **Better Spline IK.** Tails, tentacles and spines now bend along a smooth curve. The old version is still there as *Chain*.

## StarCraft II

- **Export to M3A.** Save a model's animations for an existing StarCraft II or Heroes of the Storm model, with bones matched by name.
- **Fixed:** large rotations now play correctly, and IK works properly together with rotation constraints.
- **Warcraft III to StarCraft II:** bones no longer lose their position in some animations, and building death explosions convert properly.

# 3.2.0

Changes made between 29 November and 6 December 2026.

This update opens Diablo II: Resurrected models, adds export for 3D printing, and brings two new IK solvers and more accurate cloth to Edit Mode.

## Diablo II: Resurrected

- **Diablo II: Resurrected models.** Open the game's units and models from its install or the Storage Explorer, dressed and animated with the clips the game plays for them.
- **Choose what a unit wears and plays.** The *Parts* bar picks the head, hand and shield variants, the weapon class and the clip, and can let a unit travel with its animation's own movement.
- **The game's effects** play with its models.
- **A closer look.** Hair materials and over-bright lighting are fixed, and a new *Anti-aliasing (D2R)* setting offers Off, SMAA and SMAA T2x, the game's own default.
- **Export.** D2R models can be exported but not edited yet.

## 3D printing

- **Export for 3D Printing** in the File menu writes the pose on screen as one closed solid in millimetres, for any 3D printer. Choose filament, resin, powder or a full-colour print service, and the file is written as a GLB, a 3MF or an OBJ zip to suit.
- **Set up the print.** Choose its height and the thinnest wall, add a round or square base, unite the parts into one solid, and print a building as lit or turn a glow into colour.
- **Colour.** Print the model's texture or vertex colours, or reduce it to a few filaments for Bambu Studio and OrcaSlicer, with a filament of its own for team colour.
- **Check before you print.** One tab lists every part and why it prints or does not, and another checks the solid for open edges, thin walls and enclosed voids for the printer you chose.

## Animation and physics

- **A better IK.** The IK/FK switch is keyed in each animation, a goal or pole rests on its limb and follows it, a stage can be a *Limb* or a *Chain*, and you are told when the chain cannot reach a pose.
- **Spline IK and Aim.** Spline IK bends a chain along a curve. Aim turns a bone toward a target, with a limit and a share of the turn.
- **StarCraft II animation.** Animation editing and automatic bone rigging are fixed for StarCraft II models, and so is editing their looping animations.
- **Cloth** is calculated more accurately, and baking it into keys is fixed.

## Conversion and export

- **Warcraft III to StarCraft II:** colours come across closer to the original saturation.
- **Commit to a Warcraft III map folder.** *File* ▸ *Commit* can write into a map saved as a folder, with each file at its path.

## Interface

- **Camera Sensitivity** in the *View* menu has sliders for orbit, pan, zoom and fly, shared by every workspace.
- **Windows, panels and panes remember their sizes.** *Preferences* ▸ *Interface* ▸ *Restore All* puts them back.
- **Discord.** *Help* ▸ *Join the Whiteout Discord* opens the new invitation.

# 3.1.0

Changes made between 13 October and 29 November 2026, since version 3.0.0.

Edit Mode now works on StarCraft II and Heroes of the Storm models. This update also adds IK for limbs, a rebuilt Physics workspace, and a much fuller conversion of Warcraft III models and effects to StarCraft II.

## StarCraft II and Heroes of the Storm

- **Edit Mode for both games.** Open their models, change them, or start a new one, and export it as an `.m3`. *Export to M3* has a *Check* button that lists the rules of the game's editor the file would break.
- **Materials.** Every StarCraft II material kind, including parallax, normal map blending and tri-planar layers, plus reflection and lens flare materials.
- **Effects.** Create and edit particle systems, ribbons, spline ribbons, force fields and projectors.
- **Events and names.** An event picks its sound, light or splat from the game's own lists, and names can be picked from the game's list or typed.
- **Physics.** Ragdolls and cloth for StarCraft II models, in the rebuilt Physics workspace (see *Editing tools*).
- **Lights, cameras and portraits.** Spot and directional lights, cameras with depth of field and lens settings, and the Portrait Maker.
- **Scene Merger and Rescaler** work on StarCraft II models too.
- **Shipped models are tidied on the way in.** When a StarCraft II or Heroes model enters Edit Mode, settings can drop helper bones that do nothing, remove keys that move nothing, and rebuild the limbs 3ds Max held by IK. Every animation plays as it did.
- **One model, two games.** A model can carry Warcraft III and StarCraft II profiles and switch between them. Adding a StarCraft II profile to a Warcraft III model brings its particles, ribbons, effects, child models and event objects along.

## Drawing

- **StarCraft II and Heroes of the Storm** are drawn much closer to the games: their lighting (pick any tileset light for each game in *Settings*), materials, lens flares, particles and projectors.
- **Diablo III** is drawn more accurately, with the game's own bloom.
- **See-Through** looks better in every game and can be set per mesh.

## Converting between games

- **Warcraft III to StarCraft II: effects.** Reforged's PopcornFX effects are rebuilt as StarCraft II particles, with a report of what could not be converted.
- **Warcraft III to StarCraft II: child models and event objects.** A building's birth and death models, models spawned by emitters, spawn events and ground splats now convert, with a choice of how.
- **Warcraft III to StarCraft II: abilities.** Mass Teleport, Resurrection, Rejuvenation and other spell effects come across correctly, and ribbons and beams convert faster with fewer problems.
- **Warcraft III to StarCraft II: animated textures**, such as moving water, become video textures.
- **StarCraft II and Diablo III to Warcraft III.** Particles, ribbons and effects are written as PopcornFX effects for Reforged, and Diablo III wings, flames and layered particles are baked into textures Warcraft III can draw.
- **Physics is baked on export** for StarCraft II, Diablo III and World of Warcraft models, with a *Cloth detail* setting.
- **World of Warcraft export** has an *Animations* tab to choose which animations go out and under what name.
- **Export choices are remembered** from one export to the next.
- **Fixed:** team colour glow and material brightness going to StarCraft II, ribbons and rim-light materials, and ragdoll deaths and walk speed going to Warcraft III.

## Editing tools

- **Physics workspace, rebuilt.** Work in *Rig*, *Cloth* and *Test* modes. Click a bone or its skin to fit a ragdoll body or cloth collider to it. Force fields have presets such as big explosion and energy explosion. Works for Warcraft III and StarCraft II.
- **Limb IK.** Give a hand or foot a goal and a pole, fit the goal to an animation, bake it to keys, hold a hand or foot in place over a range of time, and switch between IK and keys at any frame.
- **Posing and animation.** Save poses, tween between poses, mirror a pose, make an animation loop seamlessly, change the playback speed, and set a time range from the selected keys.
- **T-Pose tool** now stands fingers, spine and head too.
- **Boolean** in the Mesh workspace: union, intersect and subtract meshes.
- **Reduce Bones** in the Workshop takes away the bones a model can do without.
- **Copy and paste** nodes and meshes between models, bringing their materials and textures along.
- **Auto Animate Camera.** Look through a camera, move the view, and it sets the keys for you.
- **Rigging mode** moves a bone without moving its children or the mesh, and bone display can be changed.
- **Creating things is guided.** Meshes, particle systems, ribbons, force fields, hit tests and projectors tell you to click to place and drag to size.
- **Mesh tools and selection.** Make Planar has more options, symmetry and retopology are better, deleting vertices and edges is simpler, big meshes are faster, a tool that does nothing says why, and box and lasso selection work the same everywhere.
- **UV Editor and Materials.** Pick any of the model's textures as the UV backdrop, and pick a material by clicking the mesh that wears it.
- **FaceFX:** rest poses are fixed, and you are told when a face's bones have moved.

## Interface and general

- **Mouse preferences.** Set the buttons for the panels and the viewport apart, for the right or left hand, and give the side buttons commands.
- **Textures are found more often** when a model sits in a loose folder beside them, and the Storage Explorer reopens as you left it.
- **Stability.** Crashes introduced with 3.0.0 are fixed, graphics glitches are reduced, StarCraft II hit-test shapes are the right size, and WebGPU works again.
- **Web viewer** updated and faster, and the Rust packages for developers are updated.

# 3.0.0

Changes made between 18 September and 19 October 2026.

WhiteoutFlakes+ used to be a viewer. It is now an editor as well. This release adds Edit Mode for Warcraft III models, reshapes the interface around it, and draws World of Warcraft models and buildings the way the 12.1 client does.

## Edit Mode

*Edit Model* on the ribbon turns the open model into a document you can change. Every change is one step of *Undo*, whichever tool made it, and the view is drawn from the document, so what you see is what a save writes.

Edit Mode works on Warcraft III models (classic and Reforged), on glTF, FBX and OBJ files, and on a model started from nothing with *New Model* (<kbd>Ctrl</kbd>+<kbd>N</kbd>). Models from the other games stay view-only for now, but they can lend their animations and parts through the Workshop. *Save* writes the editor's own `.wem` document, and *Export* writes the file a game reads.

### Workspaces

Each workspace edits one part of the model, with its own ribbon, side panel and tools in the view. They all edit the same document.

| Workspace | What you can do |
|---|---|
| **Nodes** | Create, link and place bones, helpers, attachment points, lights, cameras, emitters, event objects and collision shapes. *Reposing* moves a joint with the mesh following and makes the result the new rest pose, and its T-Pose tool stands a figure in a T-pose or an A-pose. Constraints let one node drive another. Event objects are picked by search from the game's own sound and effect tables. |
| **Mesh** | Merge, split, duplicate and create meshes, then model at vertex, edge, border and polygon level: Extrude, Inset, Chamfer, Loop Cut, Cut, Connect, Weld, Bridge, Symmetrize, Mirror and a bending lattice. A game's triangles are joined back into quads to work on. *Retopologize* rebuilds a mesh as clean quads and keeps its UVs and skin. |
| **UV** | Mark seams, unwrap, relax, straighten, stack mirrored halves and pack, by hand in the *UV Editor* or in one press with *Quick unwrap* for a character, a prop or a hard surface. A mesh can carry several UV sets, and a check lists overlaps and stretch with a fix for each. |
| **Normals** | Set hard and soft edges by hand or by angle, make smooth groups, aim and turn single normals, and rebuild the tangents a normal map needs. |
| **Skin** | Generate weights automatically (heat, geodesic, envelopes or rigid parts), then correct them with selection commands and a paint brush. Mirror, copy and transfer weights, bend the model in *Test Pose*, and let the stress test find tears. |
| **Physics** | Give a model bodies, joints, ragdolls, cloth and force fields, and try them in the view. *Bake* records a simulation into an animation's keys, so a game with no physics of its own, such as Warcraft III, can play it. |
| **Materials** | Edit materials and their layers, blend modes and shading switches, including the six textures of a Reforged layer, on a live sample. Add textures from a game's archives or from disk, animate a layer's UVs in the *TVAnim Editor*, and build flipbooks as texture sets. |
| **Effects** | Edit particle emitters and ribbons. The selected effect plays alone on a stage, with handles in the view for its area, spread, flight and aim. |
| **Animations** | A timeline under the view. Pose with the gizmo to write keys, reach with *Auto IK*, copy poses between times and animations, manage animations and global loops in *Sequences*, and shape every track in the *Curve Editor*. *Game preview* plays the animation as the exported file would. |
| **Profiles** | One model can carry a set of materials for each target: Warcraft III Reforged, Definitive Edition, Classic and Generic. A model that carries both can be exported as a classic or a Reforged file. |
| **Workshop** | Tools that do a whole job in one press. See below. |

### Workshop tools

| Tool | What it does |
|---|---|
| **Anim Transfer** | Plays another model's animations on this skeleton and brings over the ones you choose. The donor can be a Warcraft III, World of Warcraft, StarCraft II or Diablo III model, or a glTF or FBX file. The tool pairs the bones, and you correct the pairs it got wrong. |
| **Anim Layers** | Lays animations over a main one at weights keyed over time, then bakes the result into a new animation. |
| **Track Sets** | Groups tracks that play on a layer of their own, as StarCraft II's split-body animations do. |
| **Pose Stages** | Orders the constraints, IK and physics that run on a pose after the animation. |
| **Reduce Keys** | Removes keys whose absence moves nothing further than a tolerance you set. |
| **Soft Body** | Makes a part of the model soft and lays effects over its animations: Inflate, Bulge, Jiggle, Wobble, Blobify, Drip, Squash and stretch, Melt and Ripple. A bake writes them as ordinary bone keys that any game plays. |
| **Fracture** | Breaks meshes into shards, bricks or slices, gives each piece a bone, and blasts, pulls or collapses them. A skinned figure can be cut along with its skeleton. The result can be baked into keys. |
| **Scene Merger** | Brings another model into this one as a group you can move, turn and scale. |
| **Scene Rescaler** | Resizes the whole model: meshes, nodes, animations and effects. |
| **Extents** | Shows and recomputes the bounding boxes a game culls and selects a model by. |
| **Portrait Maker** | Frames a unit's portrait as the game's console shows it, through the portrait camera and its lighting. |

### In every workspace

- A **Move, Rotate and Scale gizmo** with a choice of axes (world, local, parent or view), snapping, and numbers you can type.
- A **wheel menu** at the pointer. A right click that does not drag opens a ring of the commands that fit the selection.
- **Tools that preview first.** Most tools show their result in the view and change the model only on *Apply*.
- **Tidying on the way in.** *Edit Model* can merge meshes that draw alike, drop bones that do nothing, merge duplicate materials and remove redundant keys. None of it changes how the model looks or moves.
- **Levels of detail** for an `.mdx` are generated at export from the full-detail mesh.

### A guide and six tutorials

*Help* ▸ *Guide* (<kbd>F1</kbd>) opens an illustrated guide in your browser, at the chapter of the workspace on screen. It has a page for each workspace and six step-by-step tutorials with clips: a house modelled from a box, its UV map, its materials and normals, a repainted Water Elemental with an animated texture, a new rest pose for the grunt, and a soft body for the Water Elemental. The guide is in all eleven interface languages, and the models the tutorials use are in the samples folder.

## New user interface

- **Workspace rail.** In Edit Mode a rail down the left edge lists the workspaces. Drag its tabs into any order.
- **View bar.** Three small menus in the corner of the view replace the old *View* and *Debug* menus. The first picks the camera: *Perspective*, *Orthographic* (Warcraft III models) or one of the model's own cameras. The second picks how the model is drawn: *Shaded*, *Unshaded*, *Clay* or *See-Through*, with *Edges* over any of them, plus the debug channels and the level of detail. The third picks what else is shown: grid, particles, ribbons, markers, physics outlines and each geoset. Every workspace remembers its own choices.
- **Camera.** Zoom goes toward the pointer and carries on through the target. Pan keeps what was under the pointer under it. Hold the right button and press <kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd> <kbd>Q</kbd> <kbd>E</kbd> to fly through a large model. <kbd>Z</kbd> frames the model or the selection. Models of every game are now framed on what they actually show, so a character opens centred.
- **Panels and windows.** Side panels can be resized, torn off into floating windows and docked again. Tool windows have *Minimize* and *Maximize*, and a minimized one waits in a tray along the bottom of the view. The layout is remembered.
- **Hotkeys.** *Preferences* ▸ *Hotkeys* rebinds any command, with search and a warning when two commands share a key. Every tooltip names its command's key as it is bound now.
- **Themes.** *Preferences* ▸ *Themes* offers a dark or a light interface, and five colour themes for what is drawn over a model (gizmo axes, keys, curves, selections): Aurora, Traditional, and three made for protanopia, deuteranopia and tritanopia.
- **Left-handed mouse.** *Preferences* ▸ *Interface* swaps the mouse buttons inside the program, and resets panels and windows to where they started.
- **Document tabs.** A dot marks a tab with unsaved edits. A right click offers *Close Others*, *Close Tabs to the Right*, *Close Saved*, *Close All*, *Copy Path* and *Show in Folder*. Each tab keeps its own mode, workspace and view.
- **Menus.** The File menu gains *New Model*, *Save*, *Commit* and *Close Editor*. *Help* ▸ *About WhiteoutFlakes+* shows the version, the licence and the third-party components.
- **Picking from game archives.** Wherever the editor asks for a texture, a model or an effect, it can be picked straight out of a game's storage, several at a time.

## World of Warcraft

### World map objects

Buildings, caves and cities (`.wmo` files) now open like any other model, from disk or from the Storage Explorer under `world\wmo`.

- Materials, interiors and exteriors are drawn as the 12.1 client draws them.
- The doodads placed inside are drawn too. *Doodads* on the ribbon chooses which doodad sets show.
- Water and magma, interior fog, levels of detail and ground-detail doodads are included.
- Large ones such as Dalaran stay fast. Rooms behind closed portals and distant doodads are skipped, and models off screen are not animated.
- The new fly camera walks through them.
- They export like models, with their doodads, to WEM, MDX, glTF, FBX and OBJ.

### Lighting as in patch 12.1

World of Warcraft models are now lit by a zone's light in place of a fixed studio light. *Settings* holds the controls.

- **Zone light.** Sky, horizon and ground ambient with the sun, read from the game's own light tables. Choose a map and position, or jump to a Light row, and set the time of day.
- **Weather and states.** Storm, underwater (by liquid type and depth) and the ghost world of a dead player.
- **Zone fog**, which can be turned off for a clear look at a very large model.
- **Point lights.** A model's own lights (torches, braziers, glowing creatures, spell effects) light what is around them.
- **Shadows and ambient occlusion**, with the game's quality presets from Low to Ultra High.
- **Soft edges.** Particles and soft-edged materials fade where they meet geometry, and spell decals project onto it.

### Models

- Transparent surfaces are drawn in the game's own order. The *Depth-sort transparent M2 geometry* setting is gone.
- Many material combinations were corrected against the 12.1 shaders.
- Trees and plants sway in the wind, with a *Zone wind* setting.
- Cloth and hanging parts simulate more faithfully, and a *Unit physics* setting chooses which units push them.
- Animations blend into one another over each animation's blend time.
- A model's own cameras can be looked through.

### Converting to Warcraft III and StarCraft II

- An MDX export of a World of Warcraft model can be written for Classic or Reforged.
- Particles export as Warcraft III's own emitters or as PopcornFX effects. PopcornFX needs `cornsyrup.exe`, whose path is set under *Settings* ▸ *General*.
- Effect planes and particles that multiply several textures are baked into flipbooks or stills, at a frame rate and quality you choose.
- Attachment points take their Warcraft III or StarCraft II names, and animations take Warcraft III sequence names.
- Lights are converted to Warcraft III's falloff, so they no longer flood the whole model.
- You choose which skin profile is written, and a prefix for texture paths such as `war3mapImported\`.

## File formats and export

- **FBX and OBJ** join glTF. All three open as editable models, and any model the viewer reads exports to them. FBX carries the skeleton, skin and every animation, as takes of one file or one file per clip, with textures beside it or embedded. OBJ is a static mesh, at rest or in the pose on screen.
- **Units.** Opening a glTF, FBX or OBJ file shows the size the model will have and lets its numbers be read as another unit. FBX and OBJ exports can be written in millimetres, centimetres, metres, inches or feet.
- **Commit.** *File* ▸ *Commit* exports a model straight into an existing archive with every texture and effect it names: an `.mdx` into a Warcraft III map, campaign or MPQ, or an `.m3` into a StarCraft II map, mod or MPQ. A Warcraft III map lists the files for the World Editor's Import Manager.
- **MDX export** can remove redundant keys from the written file, and bakes physics into keys for clips that were set up to simulate.
- **Warcraft III PTR** installs can be used as a game storage.

## Warcraft III and rendering

- **Definitive Edition.** A model opened from the game's Definitive Edition files is edited and drawn with that art, as a profile of its own beside Reforged and Classic.
- **Animation blending.** Switching animation now blends as each game does, for Warcraft III, World of Warcraft and StarCraft II models.
- **Model cameras.** Warcraft III cameras carry everything the Reforged format holds, including keyed depth of field. StarCraft II and World of Warcraft models list their cameras too.
- **Sound.** Sounds stored as Ogg Vorbis now play.
- **FaceFX.** A model can name the FaceFX actor that the game lip-syncs it with.
- **Physics.** The simulation behind cloth and ragdolls was updated for every game.
- **Fixes.** Classic materials drawn through the Reforged pipeline are no longer glossy all over. Petal effects and some glows in PopcornFX effects draw correctly. Files with non-ASCII characters in their paths load. Models that spawn other models load with fewer stalls.

## Diablo III

- **The game's own shaders.** Diablo III models are now drawn by the game's own shader programs, every one their materials use, rebuilt for every graphics backend except Metal, with the game's lighting, its materials bound as the game binds them, and every pass of a material in the game's draw order. Banners, edge glows, foliage, terrain tiles and water now draw, and fading models fade instead of vanishing.
- **The game's frame.** The picture is built as the game builds it, with the game's bloom on everything that glows. *Preferences* ▸ *Diablo III* ▸ *Bloom (D3)* turns the bloom off.
- **Ground effects.** Blood pools, scorch marks and the rings under spells are cast down onto the grid from above, as the game casts them onto the floor, so they lie flat on the ground and a model standing in one hides it. While the grid is hidden they have nowhere to land and do not draw.
- **Effects.** Particles face the camera the way the game's do, spin the right way, fade into the surfaces behind them, and take the scene's light where the game's do. Effects that the game plays after a delay wait for it. Effects that the game leaves where they were fired stay there. Models spawned by an effect follow it, fade with it and disappear with it, and the ones the game gives a lifetime fade out when it ends.
- **Effects that make effects.** An effect that starts others as it begins, ends, or as each of its particles is born or dies now does so, and an effect that the game stops partway is stopped or wound down as the game does it. Effects played on a held weapon play on the weapon. Rain, snow and sandstorms fall as the game's weather does, around the camera. Particles that live a single frame no longer flash for one.
- **Export.** A Diablo III model's second UV set is now read in its own range, so it exports to `.wem` with different values than before.

## AI agents

The editor has an MCP server, so an AI agent such as Claude Code, Claude Desktop, Cursor or VS Code can work on the open model: model, unwrap, rig, skin, animate, texture and add physics. Each call is one step of *Undo*.

- Turn it on under *Settings* ▸ *General* ▸ *MCP server*, where a button copies the command that connects Claude Code.
- Only programs on your own computer can connect. Each needs a token, and a new agent asks before its first call.
- Agents can run Lua scripts over the editor's commands for longer jobs.
- *Tools* ▸ *MCP Log* lists what a connected agent has done.

## macOS

- The download is a universal build for Apple Silicon and Intel Macs.
- On a trackpad, two fingers orbit, two fingers with <kbd>Shift</kbd> pan, two fingers with <kbd>Cmd</kbd> zoom, and a pinch zooms too. *Trackpad navigation* in the settings turns this off.
- Shortcuts use <kbd>Cmd</kbd> where a Mac expects it.
- Fixed a Metal drawing error from leftover vertex state.

## Building from source

- New CMake options, all on by default, fetch the libraries behind export levels of detail, UV unwrapping, Retopologize, the MCP server and its Lua scripting: `WDX_ENABLE_MESHOPT`, `WDX_ENABLE_XATLAS`, `WDX_ENABLE_SATSUMA`, `WDX_ENABLE_MCP` and `WDX_ENABLE_LUA`. Their licences are in `THIRD-PARTY.md`.
- The Rust bindings expose the Metal backend.
