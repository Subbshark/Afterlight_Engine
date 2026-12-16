# Blueprint Input Events

In a Player3D Blueprint Class, right-click inside the Event Graph and search for **On Key Pressed**, **On Key Released**, **On Action Pressed**, or **On Action Released**. They live in the **Input** category. Click the node's value to pick a named keyboard key or a Button action from the project's Input Map. You can also select the value in the Blueprint Details panel.

- **On Key Pressed (E)** follows that keyboard key even after an action is rebound.
- **On Action Pressed (Interact)** follows the Input Map instead, including its mapped keyboard, controller or virtual input binding.
- Pressed and Released run on their respective input edges while the game is running, not each frame the control is held. They go to the active possessed player, not every copy of a Blueprint. A release is an input-state edge, not a guarantee that this graph received its corresponding press (for example if the player paused).
- Events do not consume input or replace built-in movement. If a key also triggers the selected action and both nodes are wired, both may run. Existing **On Jump** retains its separate override behavior.

Connect the event's execution output, then Compile, Save, and Play. Unconnected nodes are inert. Action Events take Button actions in the picker; analog movement/look use the existing axis queries. Selectors are saved graph literals, not wire inputs. Raw keyboard events are not a replacement for mapped touch or controller controls.
