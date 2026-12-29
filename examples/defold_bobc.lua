-- Bob-C -> Defold Engine Asset Pipeline & Live HTTP Bridge
-- 1) Build-time LOD export (run via editor script or Makefile):
--      bobc eval assets/prop.pipe -o assets/prop.glb --lod 0.5,0.25
--    Generates 16-bit indexed, smooth-shaded, UV-mapped GLB + LOD1/LOD2 ready for Defold Mesh/Model components.
-- 2) Runtime / Editor live iteration via warm loopback HTTP API (`bobc serve model.pipe --port 8765`):

local M = {}

function M.eval_pipe(server_url, pipe_source, cb)
    http.request(server_url .. "/api/eval", "POST", function(self, id, res)
        if cb then
            cb(res.status == 200, res.response)
        end
    end, { ["Content-Type"] = "text/plain" }, pipe_source)
end

function M.verify_scene(server_url, cb)
    http.request(server_url .. "/api/verify?no_overlap=1&require_visible=1", "POST", function(self, id, res)
        if cb then
            cb(res.status == 200, res.response)
        end
    end, {}, "")
end

function M.fetch_glb(server_url, cb)
    http.request(server_url .. "/api/model.glb", "GET", function(self, id, res)
        if cb then
            cb(res.status == 200, res.response)
        end
    end)
end

return M
