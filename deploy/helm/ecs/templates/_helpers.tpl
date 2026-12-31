{{/*
The NF's config: the generated files/ecs.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "ecs.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/ecs.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
