-- ============================================================================
-- Task & Inventory Manager Utility
-- A self-contained, medium-length Lua script demonstrating tables,
-- metatables (OOP), file I/O serialization, and string formatting.
-- ============================================================================

local TaskManager = {}
TaskManager.__index = TaskManager

-- Constructor
function TaskManager.new(filename)
    local self = setmetatable({}, TaskManager)
    self.filename = filename or "tasks_db.txt"
    self.tasks = {}
    self.next_id = 1
    return self
end

-- Add a new task
function TaskManager:add(title, priority, tags)
    assert(type(title) == "string" and #title > 0, "Title must be a non-empty string")
    priority = priority or "medium"
    tags = tags or {}

    local task = {
        id = self.next_id,
        title = title,
        priority = priority:lower(),
        completed = false,
        tags = tags,
        created_at = os.date("%Y-%m-%d %H:%M:%S")
    }

    table.insert(self.tasks, task)
    self.next_id = self.next_id + 1
    return task.id
end

-- Mark a task as completed by ID
function TaskManager:complete(id)
    for _, task in ipairs(self.tasks) do
        if task.id == id then
            task.completed = true
            return true
        end
    end
    return false
end

-- Filter tasks by status or priority
function TaskManager:filter(predicate)
    local results = {}
    for _, task in ipairs(self.tasks) do
        if predicate(task) then
            table.insert(results, task)
        end
    end
    return results
end

-- Save tasks to a simple pipe-delimited flat file
function TaskManager:save()
    local file, err = io.open(self.filename, "w")
    if not file then
        return false, "Failed to open file for writing: " .. tostring(err)
    end

    for _, task in ipairs(self.tasks) do
        local tag_str = table.concat(task.tags, ",")
        local line = string.format(
            "%d|%s|%s|%s|%s|%s\n",
            task.id,
            task.title:gsub("|", "/"),
            task.priority,
            tostring(task.completed),
            tag_str,
            task.created_at
        )
        file:write(line)
    end

    file:close()
    return true
end

-- Load tasks from flat file
function TaskManager:load()
    local file = io.open(self.filename, "r")
    if not file then
        return false, "No existing database file found."
    end

    self.tasks = {}
    local max_id = 0

    for line in file:lines() do
        local id, title, priority, completed, tag_str, created_at =
            line:match("^(%d+)|([^|]+)|([^|]+)|([^|]+)|([^|]*)|(.+)$")

        if id then
            local num_id = tonumber(id)
            local tags = {}
            for tag in tag_str:gmatch("([^,]+)") do
                table.insert(tags, tag)
            end

            table.insert(self.tasks, {
                id = num_id,
                title = title,
                priority = priority,
                completed = (completed == "true"),
                tags = tags,
                created_at = created_at
            })

            if num_id > max_id then
                max_id = num_id
            end
        end
    end

    self.next_id = max_id + 1
    file:close()
    return true
end

-- Pretty-print tasks to console
function TaskManager:print_all(list)
    list = list or self.tasks
    print(string.rep("-", 72))
    print(string.format("%-4s | %-6s | %-8s | %-30s | %s", "ID", "Done", "Priority", "Title", "Tags"))
    print(string.rep("-", 72))

    for _, t in ipairs(list) do
        local status = t.completed and "[X]" or "[ ]"
        local tag_list = #t.tags > 0 and table.concat(t.tags, ", ") or "-"
        print(string.format(
            "%-4d | %-6s | %-8s | %-30s | %s",
            t.id,
            status,
            t.priority:upper(),
            t.title:sub(1, 30),
            tag_list
        ))
    end
    print(string.rep("-", 72))
end

-- ============================================================================
-- Example Execution
-- ============================================================================

local manager = TaskManager.new("my_tasks.txt")

manager:add("Verify ESP-IDF partition offsets", "high", {"embedded", "esp32"})
manager:add("Refactor UART ring buffer handler", "high", {"c", "firmware"})
manager:add("Update project README documentation", "low", {"docs"})
manager:add("Benchmark LittleFS write speed", "medium", {"storage", "testing"})

manager:complete(1)

print("All Tasks:")
manager:print_all()

print("\nPending High-Priority Tasks:")
local urgent = manager:filter(function(t)
    return not t.completed and t.priority == "high"
end)
manager:print_all(urgent)

local ok, err = manager:save()
if ok then
    print("\nSaved tasks successfully to " .. manager.filename)
else
    print("\nError: " .. err)
end
