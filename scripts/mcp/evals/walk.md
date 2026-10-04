Use the whiteoutflakes MCP tools to animate a walk.

- Start a new Reforged document. Build a simple figure about 100 units tall: a torso box, and two legs (cylinders cut into a few segments) standing on the ground.
- Rig it as a biped without attachments, fitted to the parts you built, and skin it.
- Add a looping clip named Walk, 1000 ms long. The legs swing alternately. The left foot is planted on the ground and holds still from 100 to 400 ms. The loop is seamless.
- Check it with pose_query (foot_slide on the left foot, and the loop seam) and validate anim, then render a filmstrip.
- Save the document as {OUT}/walk.wem. The only folder you may write into is {OUT}.

Stop when the file is saved.
