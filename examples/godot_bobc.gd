# Bob-C -> Godot 4.x Live Procedural Asset Bridge (via warm loopback HTTP REST API)
# Start Bob-C once:  bobc serve model.pipe --port 8765
# Then call eval_and_load(pipe_script) from any Node3D to hot-swap watertight PBR GLB assets!
class_name BobcLiveLoader
extends Node3D

@export var server_url: String = "http://127.0.0.1:8765"

func eval_and_load(pipe_script: String) -> void:
	var eval_req := HTTPRequest.new()
	add_child(eval_req)
	eval_req.request_completed.connect(func(_res: int, code: int, _hdrs: PackedStringArray, _body: PackedByteArray):
		eval_req.queue_free()
		if code == 200:
			_fetch_glb()
		else:
			push_error("Bob-C eval failed (HTTP %d)" % code)
	)
	eval_req.request(server_url + "/api/eval", ["Content-Type: text/plain"], HTTPClient.METHOD_POST, pipe_script)

func _fetch_glb() -> void:
	var glb_req := HTTPRequest.new()
	add_child(glb_req)
	glb_req.request_completed.connect(func(_res: int, code: int, _hdrs: PackedStringArray, body: PackedByteArray):
		glb_req.queue_free()
		if code != 200:
			push_error("Bob-C GLB fetch failed (HTTP %d)" % code)
			return
		var doc := GLTFDocument.new()
		var state := GLTFState.new()
		if doc.append_from_buffer(body, "", state) == OK:
			for c in get_children():
				if c.name == "BobC_Scene":
					c.queue_free()
			var scene := doc.generate_scene(state)
			scene.name = "BobC_Scene"
			add_child(scene)
	)
	glb_req.request(server_url + "/api/model.glb")
