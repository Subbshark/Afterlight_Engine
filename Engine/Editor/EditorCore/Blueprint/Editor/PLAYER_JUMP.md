# Player Jump in the Event Graph

In the Entity Editor, choose **Blueprint → Player** and open the **Event Graph**
tab for that object's Blueprint Class. The graph remains part of the same Class
file. Open the node menu, add **On Jump**, and connect it to **Jump** (or a branch
that decides whether to jump). Compile and save. Try it from Level **Play** or a
game build, with a possessed Player3D. Entity Editor Simulate is not a possession
or player-input test.

The graph receives the named **Jump** press from the project's Input Map, never
a raw key. Keyboard, gamepad and other sources that supply that action share the
same edge. Holding it does not repeat the event. A connected, valid handler takes
over that player's default jump; an unwired, missing or invalid graph keeps the
stock jump. Only one wired On Jump is allowed per graph. No changes are needed in
existing Class graphs. Move, Look and dispatchers are outside this change.
